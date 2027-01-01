#include "stdafx.h"
#include "ByteView.h"

// Black Ops Cold War (T9) on the disk template: a ZonekitZone with the t9 profile, served to the
// live Cold War readers (GameBlackOpsCW). What is Cold War's own: asset names are 60-bit hashes
// (named from the name index when known), the string slots come from the zone's own string table,
// its text encrypted (StringCipher.h).
// Zones come from CASC (casc:<pattern>, .fd patches applied), streamed data from the .xsub packages.

#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "FileSystems.h"
#include "Games/Treyarch/TreyarchAir.h"
#include "Games/Treyarch/TreyarchAnimOwners.h"
#include "Games/Treyarch/TreyarchCamos.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "GameBlackOpsCW.h"
#include "Games/T9/CamoLook.h"
#include "Games/Treyarch/TreyarchHashNames.h"
#include "Games/Treyarch/TreyarchLevelNames.h"
#include "Games/Treyarch/TreyarchMaps.h"
#include "Games/Treyarch/TreyarchProbeLight.h"
#include "Games/Treyarch/TreyarchMaterialBooks.h"
#include "Games/Treyarch/TreyarchMeshes.h"
#include "MapLive.h"
#include "MapSplines.h"
#include "ModelPreview.h"
#include "Games/Treyarch/TreyarchPackages.h"
#include "Games/Treyarch/TreyarchScriptBundles.h"
#include "Games/Treyarch/TreyarchWeaponStats.h"
#include "Games/Common/Adm3.h"
#include "Games/IW/IwctxReaders.h"
#include "ClipMap.h"
#include "StringCipher.h"
#include "Terrain.h"
#include "XSUBCache.h"
#include "ZonekitZone.h"
#include "WraithNameIndex.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>

uint32_t GetFrameRate(uint8_t Index);   // GameBlackOpsCW.cpp's: a sound_asset's rate index in Hz

namespace
{
    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;   // Cold War's asset name hashes are 60-bit
    // GfxImage (BOCWGfxImage): its semantic u8 at 0xb4, 4 a normal map
    constexpr int64_t ImageSemantic = 0xb4;
    constexpr uint8_t NormalMapSemantic = 4;

    namespace fs = std::filesystem;

    using DiskGame::Context;
    using DiskGame::ExportOptions;
    using DiskGame::Kind;
    using DiskGame::Totals;

    // where a run's fast files pulled from the packages are kept
    std::string FastFileDir(const ExportOptions& Options)
    {
        return !Options.Cache.empty() ? Options.Cache : (fs::temp_directory_path() / "greyhound_t9ff").string();
    }

    class ColdWarZone final : public ZonekitZone, public Treyarch::ICamoZone
    {
    public:
        explicit ColdWarZone(std::string Path) : ZonekitZone(std::move(Path))
        {
            // scriptparsetree {hash, buffer 8, u32 len 0x10}: a GSCOBJ of the T9 VM, decompiled by acts;
            // its string literals are encrypted (first byte 0x80-0xBF), decrypted by the game's own
            // function, which acts finds in the dumped exe
            Exports(Kind::Script, [this](const Context& C, Totals& T) {
                constexpr Scripts::Vm T9Vm{ Scripts::Tool::Acts, "", "pc", "c", "BlackOpsColdWar_dump.exe" };
                ExportScripts(C, T, T9Vm, { { "scriptparsetree", [this](int64_t Pos, Scripts::Script& S) {
                                  S.Compiled = true;
                                  return BytesAt(PointerAt(Pos + 8), At<uint32_t>(Image(), Pos + 0x10), S.Bytes);
                              } } });
            });
            ExportsGdt();
            const auto Decrypted = [this](const std::string& Raw) {
                std::string Error, Text;
                return CipherTable(Error) && ColdWar::DecryptString(Raw, Text) ? Text : Raw;
            };
            // with the materials, models and images, which the other games leave to matlinks
            ExportsAssetRefs(Decrypted, { "material", "xmodel", "image" });
            // material (0x158, the t9 table): its image records at 0x30 (0x18 each {image 0, semantic
            // hash u32 8}, BOCWXMaterialImage), their u8 count at 0x148; an image (BOCWGfxImage) {hash
            // 0, format u32 0x9c, width u16 0xa0, height 0xa2}; an xmodel's materials: a list of 0x20
            // per LOD at 0x60 (u16 LOD count 0x70, the table's f1bea7c0_e2), the first one's
            {
                MaterialLinkLayout M;
                M.SlotCount = 0x148, M.Slots = -1, M.Images = 0x30;
                M.RecordSize = 0x18, M.RecordSemantic = 8, M.RecordImage = 0;
                M.ImageHash = 0, M.ImageWidth = offsetof(BOCWGfxImage, LoadedMipWidth), M.ImageHeight = offsetof(BOCWGfxImage, LoadedMipHeight);
                M.ImageFormat = offsetof(BOCWGfxImage, ImageFormat), M.WideFormat = true;
                M.ModelLods = offsetof(BOCWXModel, MaterialHandlesPtr), M.ModelLodCount = offsetof(BOCWXModel, NumLods), M.ModelLodStride = 0x20;
                ExportsMaterialLinks(M);
            }
            // the weapon assets as struct dumps: weapon (WeaponDef 0x1918, its name hash at 0), its tunables
            // (0x1418, a hash at 0x30 distinct on each of mp_common's 100, 0 its bounce pointers), style
            // settings, blueprints, attachments; their fields named by the gdt weapon layouts
            ExportsStructDumps(Kind::Weapons,
                               { { "weapon" }, { "weapontunables", -1, {}, 0x30 }, { "weaponstylesettings" }, { "weaponfull" }, { "weaponblueprint" },
                                 { "weaponsecondarymovement" }, { "attachment" }, { "attachmentunique" }, { "attachmenttable" } },
                               Decrypted, "weapon");
            // the attachments (Rifling games/coldwar.md, BlackOpsColdWar_dump.exe): 0x7ff638fe54b0 takes up to
            // 8, the slot of each from the weapon id's 6-bit fields (>> 0xa ... 0x34), from the WeaponDef's
            // table at 0x620; fire time x each one's 0x3f4 (0x7ff638fcfa40), clip x 0x444 (0x7ff63a7a22e0),
            // pellets 0x440, hit locations x 0x130[loc] (0x7ff638fe75c0); damage / range scales 0xa4 / 0xbc
            // and the global range 0x94 add their deviations (0x7ff638fce8b0, 0x7ff638fd2660); the unique of
            // the same slot (0x628): damage 0x594 / 0x5ac, clip 0x974
            static const Treyarch::WeaponStats::AttachmentLayout Attachments = [] {
                Treyarch::WeaponStats::AttachmentLayout L;
                L.List = 0x620, L.Uniques = 0x628;
                L.RangeScale = 0x94, L.DamageScales = 0xa4, L.RangeScales = 0xbc, L.FireTimeScale = 0x3f4, L.ClipScale = 0x444, L.ShotCount = 0x440;
                L.Locations = 0x130, L.SumOfDeviations = true;
                L.UniqueDamage = 0x594, L.UniqueRanges = 0x5ac, L.UniqueClip = 0x974;
                L.Notes = "Cold War (BlackOpsColdWar_dump.exe, Rifling games/coldwar.md): up to 8 attachments, each's slot from\n"
                          "the weapon id's 6-bit fields in the table at WeaponDef 0x620 (0x7ff638fe54b0). Fire time x 0x3f4\n"
                          "(0x7ff638fcfa40), clip x 0x444 and the unique's clip 0x974 (0x7ff63a7a22e0), pellets 0x440, hit\n"
                          "locations x 0x130 + 4 x location (0x7ff638fe75c0, when not 1): products over the attachments. The\n"
                          "damage and range scales 0xa4.. / 0xbc.. (0x7ff638fce8b0) and the global range 0x94 (0x7ff638fd2660)\n"
                          "ADD their deviations: 1 + sum(s - 1), at least 0 (two range attachments at 1.1 give 1.2, not 1.21).\n"
                          "One attachment a row, both rules give the attachment's own scale. The unique (WeaponDef 0x628, same\n"
                          "slot): its damage table 0x594 / 0x5ac when set. Zombies' rarity and Pack-a-Punch multipliers: the\n"
                          "weapon's zm_ columns (weapon_stats.csv), not applied here.\n";
                return L;
            }();
            // the shot cycle (Rifling games/coldwar.md, Shot cycle, BlackOpsColdWar_dump.exe): Black Ops 4's
            // code, offsets aside. The shot start 0x7ff637c61a90 (fire time, intro 0xf74 / 0xf78 through
            // 0x7ff638fd1d40 / 0x7ff638fd1d50, fireDelay 0xf3c into ps+0xe70, added when u8 0x1390); bolt
            // action u8 0x12c8, shotsBeforeRechamber 0x1038 (0x7ff638fe24f0, attachment 0x46c), u8 0x13d9;
            // the rechamber 0x7ff637c1d8b0 (state 0xa): 0xfcc x 0x3d0 (0x7ff638fe0220), 0xfc8 x 0x3d4
            // (0x7ff638fe0190); after a burst (0x7ff637c621c0) 0xf00 x 0x3f8 (0x7ff638fce080), step 0xf04
            // / min 0xf08 (attachments 0x3fc / 0x400); the charge 0x7ff637c0f180: hold 0xf64, levels 0x126c,
            // time 0x1274; fire type override attachment u8 0x91 / int 0x60 (0x7ff638fcfb10), burst count 0x43c
            static const char* const FireTypes[] = { "Full Auto", "Single Shot", "Burst", "Auto Burst", "Auto Stacked Fire", "All Locked", "Minigun",
                                                     "Charge Shot", "Charge Shot Burst", "Charge Shot Auto Burst", "Jetgun", "Melee", "Aim Only",
                                                     "None", "Legacy Single", "AP Single" };
            static const Treyarch::WeaponStats::CycleLayout Cycle = [] {
                Treyarch::WeaponStats::CycleLayout Y;
                Y.Tunables = 0xa38;
                Y.WeaponType = 0x5ac, Y.FireDelay = 0xf3c, Y.DelayInCycle = 0x1390, Y.BoltAction = 0x12c8, Y.ShotsBeforeRechamber = 0x1038, Y.NoRechamberEachShot = 0x13d9;
                Y.RechamberTime = 0xfcc, Y.RechamberBoltTime = 0xfc8, Y.BurstDelay = 0xf00, Y.BurstDelayStep = 0xf04, Y.BurstDelayMin = 0xf08;
                Y.IntroLength = 0xf74, Y.IntroFireTime = 0xf78, Y.ChargeHold = 0xf64, Y.ChargeLevels = 0x126c, Y.ChargeTime = 0x1274;
                Y.AttRechamberScale = 0x3d0, Y.AttRechamberBoltScale = 0x3d4, Y.AttBurstDelayScale = 0x3f8, Y.AttBurstDelayStep = 0x3fc,
                Y.AttBurstDelayMin = 0x400, Y.AttShotsBeforeRechamber = 0x46c, Y.AttIntroLengthScale = 0x3f0, Y.AttIntroFireTimeScale = 0x3ec;
                Y.AttFireTypeSet = 0x91, Y.AttFireType = 0x60, Y.AttBurstCount = 0x43c;
                Y.FireTypes = FireTypes, Y.FireTypeCount = 16;
                Y.Notes = "Cold War (BlackOpsColdWar_dump.exe, tunables = WeaponDef 0xa38; Black Ops 4's code, offsets aside):\n"
                          "fire_delay_ms 0xf3c (the shot start 0x7ff637c61a90 into the weapon delay ps+0xe70, the weapon frame\n"
                          "0x7ff637c621c0 counting it down beside the weapon time ps+0xe6c), fire_delay_in_cycle u8 0x1390;\n"
                          "bolt_action u8 0x12c8, shots_before_rechamber 0x1038 (0x7ff638fe24f0, attachment 0x46c),\n"
                          "no_rechamber_each_shot u8 0x13d9; the rechamber 0x7ff637c1d8b0 (state 0xa): rechamber_ms 0xfcc x\n"
                          "attachment 0x3d0 (0x7ff638fe0220), rechamber_bolt_ms 0xfc8 x 0x3d4 (0x7ff638fe0190); burst_delay_ms\n"
                          "0xf00 x 0x3f8 (0x7ff638fce080), step 0xf04 / min 0xf08 (0x7ff638fce090 / 0x7ff638fce130,\n"
                          "attachments 0x3fc / 0x400); intro_shots 0xf74 x 0x3f0, intro_fire_time_ms 0xf78 x 0x3ec\n"
                          "(0x7ff638fd1d40 / 0x7ff638fd1d50); charge hold 0xf64, levels 0x126c, time 0x1274 (0x7ff637c0f180,\n"
                          "0x7ff637be30f0); an attachment's fire type: u8 0x91 set, int 0x60 (0x7ff638fcfb10, the exe's names\n"
                          "rdata 0x7ff63df88690), its burst count 0x43c (0x7ff638fcdf40).\n";
                return Y;
            }();
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) { Treyarch::WeaponStats::Export(*this, C, T, "Black Ops Cold War", &Attachments, &Cycle); });
            Exports(Kind::MapEnts, [this](const Context& C, Totals& T) { Treyarch::ExportMapEnts(C, T, Name(), EntityString()); });
            // the map tables (each map's settings: maptable, its maptableentry assets) and the AI types
            // (a flat struct, its settings bundle among its pointers) as struct dumps
            ExportsStructDumps(Kind::MapInfo, { { "maptable" }, { "maptableentry" }, { "maptablelist" } }, Decrypted);
            // with them the operators (characterbodytype 0xe0: its name's localize hash 0x8, its outfits' count
            // 0x40 and list 0x48) and their outfits (playeroutfit 0xf0: the skins' count 0xe0 and rows 0xe8, 0x60
            // each {name's localize hash 0, description's 8, the skin's id 0x18, variant 0x5c}; the models it wears
            // among its pointers): tools/display-names reads them
            const auto Outfit = [] {
                DumpType O{ "playeroutfit" };
                O.Fields = { { "0x0010", { "displayName", "hash" } }, { "0x00e0", { "skinCount", "i32" } }, { "0x00e8", { "skins", "rows", 0xe0, 0x60 } } };
                for (int Row = 0; Row < 32; Row++)   // (5 at most in the install)
                    for (const auto& [At, Name, As] : { std::tuple{ 0, "displayName", "hash" }, { 8, "description", "hash" }, { 0x18, "id", "hash" }, { 0x5c, "variant", "i32" } })
                        O.Fields[std::format("0x00e8/0x{:04x}", Row * 0x60 + At)] = { std::format("[{}].{}", Row, Name), As };
                return O;
            };
            const DumpType Operator{ "characterbodytype", -1, { { "0x0008", { "displayName", "hash" } }, { "0x0040", { "outfitCount", "i32" } } } };
            ExportsStructDumps(Kind::AiTypes, { { "aitype" }, Operator, Outfit() }, Decrypted);
            // scriptbundle (0x30, acts' cw unlinker): bundles/<zone>/<settings type>/<name>.json, its
            // script strings the zone's decrypted ones
            Exports(Kind::ScriptBundles, [this](const Context& C, Totals& T) {
                if (!SlotsRead)
                {
                    Slots = ZoneStrings(Zone());
                    SlotsRead = true;
                }
                const Treyarch::BundleZone Z{ &Image(), [this](uint64_t A) { return Off(A); },
                                              [this](uint32_t I) { return I < Slots.size() ? Slots[I] : std::string(); },
                                              [this](uint64_t H) { return HashName(H); }, HashMask };
                ExportJsonAssets(Kind::ScriptBundles, C, T, "scriptbundle", [&](int64_t Pos, const std::vector<std::pair<int64_t, int64_t>>& Reads, std::string& Folder, std::string& Json) {
                    return Treyarch::ReadScriptBundle(Z, Treyarch::BundleLayout::ColdWar, Pos, Reads, Folder, Json);
                });
            });
            Exports(Kind::Model, [this](const Context& C, Totals& T) {
                LoadMeshesElsewhere(C, T, Kind::Model);
                ExportLive(Kind::Model, ModelType(), C, T);
                TellBooksUnread(T, Kind::Model);
            });
            Exports(Kind::Map, [this](const Context& C, Totals& T) {
                LoadMeshesElsewhere(C, T, Kind::Map);
                ExportMap(C, T);
                TellBooksUnread(T, Kind::Map);
            });
            // the images, pixels from the .xsub packages (the live LoadXImage): a map's textures
            Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
            // the sound_assets, Opus from the .xsub packages (the live ReadXSound)
            Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
            // fx (0x90, elements 0x340) as far as the tables say: types, visuals, effects started
            ExportsFx("fx", [this](const Context& C, Totals& T) {
                auto Z = EffectView();
                // an effect started is named as its own file is (fx_<hash> when no index names it), so
                // the reference finds it
                std::unordered_set<int64_t> Effects;
                for (const auto& I : Walk().Instances)
                    if (OwnerIs(I, "fx")) Effects.insert(I.Pos);
                Z.AssetName = [this, &Effects](int64_t P) { return Effects.count(P) ? AssetName(Kind::Fx, P) : NamedAsset("asset", P); };
                // an element's sounds: 60-bit name hashes (Prefix_<hex> when no index names them)
                Z.Hashed = [this](uint64_t H, const char* Prefix) {
                    std::string N = HashName(H & HashMask);
                    if (N.empty()) N = std::format("{}_{:x}", Prefix, H & HashMask);
                    return N;
                };
                // with the images: each material's names them, and they are written
                std::set<std::string> Images;
                auto Read = Treyarch::MaterialReader([](uint64_t A) { return GameBlackOpsCW::ReadXMaterial(A); }, [this](uint64_t A) { return Off(A); });
                Z.ReadMaterials(C, [&Images, Read](uint64_t A, Treyarch::EffectZone::MaterialInfo& M) {
                    if (!Read(A, M)) return false;
                    for (const auto& I : M.Images) Images.insert(I.Name);
                    return true;
                }, false);
                ExportEffects(C, T, "fx", [&](int64_t Pos, const std::string& N, std::string& J) {
                    return Treyarch::ReadEffect(Z, Treyarch::EffectLayout::ColdWar, Pos, N, J);
                });
                ExportMaterialImages(std::move(Images), C, T);
            });
            // rawfile and luafile (0x18) {hash, u32 len 8, buffer 0x10 (len + 1 read)}, as they are
            // (rawfilepreproc and rawtextfile, the same shape, are encrypted: not written)
            Exports(Kind::Rawfile, [this](const Context& C, Totals& T) {
                ExportRawfiles(C, T, { { "rawfile", [this](int64_t Pos, std::string&, std::vector<uint8_t>& Bytes) { return RawBytes(Pos, { 8, 0x10 }, Bytes); } },
                                       { "luafile", [this](int64_t Pos, std::string& Name, std::vector<uint8_t>& Bytes) {
                                            if (!RawBytes(Pos, { 8, 0x10 }, Bytes)) return false;
                                            NameLua(Name, Bytes);
                                            return true;
                                        } } });
            });
            // the weapon camos (weaponcamo, camo table, camo items, localized names): ExportCamos below
            Exports(Kind::Camo, [this](const Context& C, Totals& T) { ExportCamos(C, T); });
            Exports(Kind::Data, [this](const Context& C, Totals& T) {
                ExportStringTables(C, T, "stringtable", [this](int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) {
                    return TypedCells(Pos, Columns, Rows, Cells);
                });
            });
        }

        // stringtable (0x38) {hash, u32 columns 8, rows 0xc, cells 0x18 of 0x10 bytes {8-byte value, u32,
        // type u8 0xc}}, the types Black Ops 4's (a string unless 2 to 8, its text encrypted as the
        // zone's strings; 2 a hash #name, 4 an int, 5 a float, 6 a bool, 7 a localized hash &#name,
        // 8 a raw hash 8#name, 3 unknown: its value as hex)
        bool TypedCells(int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) const
        {
            Columns = At<uint32_t>(Image(), Pos + 8), Rows = At<uint32_t>(Image(), Pos + 0xc);
            const uint64_t All = (uint64_t)Columns * Rows;
            Cells.clear();
            if (All == 0) return true;
            const int64_t At0 = Off(PointerAt(Pos + 0x18));
            if (At0 < 0 || All > (1u << 24) || (uint64_t)At0 + All * 0x10 > Image().size()) return false;
            std::string Error;
            const bool Cipher = CipherTable(Error);
            const auto Hash = [this](const char* Prefix, uint64_t H) {
                const std::string N = HashName(H & HashMask);
                return std::string(Prefix) + (N.empty() ? std::format("{:x}", (unsigned long long)(H & HashMask)) : N);
            };
            for (uint64_t K = 0; K < All; K++)
            {
                const int64_t Cell = At0 + (int64_t)K * 0x10;
                const uint64_t V = At<uint64_t>(Image(), Cell);
                const uint8_t Type = At<uint8_t>(Image(), Cell + 0xc);
                switch (Type)
                {
                case 2: Cells.push_back(Hash("#", V)); break;
                case 3: Cells.push_back(std::format("u3?{:x}", (unsigned long long)V)); break;
                case 4: Cells.push_back(std::to_string(At<int32_t>(Image(), Cell))); break;
                case 5: Cells.push_back(std::format("{}", At<float>(Image(), Cell))); break;
                case 6: Cells.push_back(At<uint8_t>(Image(), Cell) ? "TRUE" : "FALSE"); break;
                case 7: Cells.push_back(Hash("&#", V)); break;
                case 8: Cells.push_back(Hash("8#", V)); break;
                default:
                {
                    std::string Text;
                    const std::string Raw = TextAt(Cell);
                    Cells.push_back(Cipher && ColdWar::DecryptString(Raw, Text) ? Text : Raw);
                }
                }
            }
            return true;
        }

        // its characters' bodies and heads, from its anim owners' facts (TreyarchAnimOwners::BodyHeads)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Documents(Docs);
            return TreyarchAnimOwners::BodyHeads(Docs);
        }

        // with its anim owners' facts (TreyarchAnimOwners.h): aitype (0x12f8: its name a string at
        // 8, characters 0x798, animmappingtables 0x800), character (bodies and heads at 0x60-0x78),
        // xmodelalias (models from 8), animmappingtable {hash, aliases 8, lists 0x10, count 0x18} of
        // lists {u32 count, XAnim* array 8}, weapon (view model 0xaf8, szXAnims 0x4d0,
        // its 128 attachmentuniques 0x628 with theirs at 0x508)
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            TreyarchAnimOwners::Layout L;
            L.AiText = 8, L.Characters = 0x798, L.AnimMaps = 0x800;
            L.Body = 0x60, L.BodyAlias = 0x68, L.Head = 0x70, L.HeadAlias = 0x78;
            L.AliasModels = 8, L.AliasSlots = 50;
            L.EntrySize = 0x10, L.EntryAnims = 8, L.EntryCount = 0;
            L.GunModel = 0xaf8, L.WeaponAnims = { { 0x4d0, 404 } };
            L.UniqueType = "attachmentunique", L.Uniques = 0x628, L.UniqueSlots = 128, L.UniqueAnims = { { 0x508, 404 } };
            TreyarchAnimOwners::ZoneView V;
            V.Image = &Image();
            V.Off = [this](uint64_t A) { return Off(A); };
            V.Assets = [this](const char* Type) {
                std::vector<int64_t> P;
                for (const auto& I : Walk().Instances)
                    if (I.Parent < 0 && OwnerIs(I, Type)) P.push_back(I.Pos);
                return P;
            };
            V.Model = [this](int64_t P) { return AssetName(Kind::Model, P); };
            V.Anim = [this](int64_t P) { return AssetName(Kind::Anim, P); };
            V.Hashed = [this](uint64_t H, const char* Prefix) {
                const std::string N = HashName(H);
                return N.empty() ? std::format("{}_{:x}", Prefix, (unsigned long long)H) : N;
            };
            V.Text = [this](uint64_t A) {
                std::string Error, Text;
                const std::string Raw = StringAt(A);
                return CipherTable(Error) && ColdWar::DecryptString(Raw, Text) ? Text : Raw;
            };
            V.HashMask = HashMask;
            V.Key = IndexKey();
            Out.emplace_back(TreyarchAnimOwners::DocumentName, TreyarchAnimOwners::Text(TreyarchAnimOwners::Read(V, L)));
        }

        // the material headers the common zones' books filled, and those they did not
        void Measures(DiskGame::Totals& T) const override
        {
            ZonekitZone::Measures(T);
            CommonMaterials.Measure(T, Name(), [this](uint64_t H) { return HashName(H); });
        }

    protected:
        const char* Profile() const override { return "t9"; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        // its images' records (BOCWGfxImage: its in-zone pixels, its mips' table) served from the
        // zone's heads, the zone not read
        static_assert(sizeof(BOCWGfxImage) == 0xd0 && offsetof(BOCWGfxImage, LoadedMipPtr) == 0x28 && offsetof(BOCWGfxImage, GfxMipsPtr) == 0x30 &&
                      offsetof(BOCWGfxImage, LoadedMipSize) == 0x98 && offsetof(BOCWGfxImage, GfxMipMaps) == 0xb8 && sizeof(BOCWGfxMip) == 32);
        HeadSpec Heads() const override
        {
            HeadSpec S;
            S.Type = "image";
            S.Size = sizeof(BOCWGfxImage);
            S.Data = { { offsetof(BOCWGfxImage, LoadedMipPtr),
                         [](ByteView R) { return (uint64_t)ExportNaming::At<uint32_t>(R, offsetof(BOCWGfxImage, LoadedMipSize)); }, 256 << 10 },
                       { offsetof(BOCWGfxImage, GfxMipsPtr),
                         [](ByteView R) { return (uint64_t)ExportNaming::At<uint8_t>(R, offsetof(BOCWGfxImage, GfxMipMaps)) * sizeof(BOCWGfxMip); } } };
            return S;
        }
        // what GameBlackOpsCW::LoadXImage writes of an image: the largest mip the packages hold
        // (its size and DXGI format make its bytes: its record's size is no measure of them), else
        // its pixels in the zone
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override
        {
            if (K != DiskGame::Kind::Image || Pos + (int64_t)sizeof(BOCWGfxImage) > (int64_t)Image().size()) return;
            const auto I = At<BOCWGfxImage>(Image(), Pos);
            const int64_t Table = Off(PointerAt(Pos + offsetof(BOCWGfxImage, GfxMipsPtr)));
            uint32_t Size = 0, Width = 0, Height = 0;
            for (uint32_t M = 0; Table >= 0 && M < I.GfxMipMaps && Table + (M + 1) * (int64_t)sizeof(BOCWGfxMip) <= (int64_t)Image().size(); M++)
            {
                const auto Mip = At<BOCWGfxMip>(Image(), Table + M * (int64_t)sizeof(BOCWGfxMip));
                if (Mip.Size <= Size || Mip.HashID == 0 || CoDAssets::GamePackageCache == nullptr || !CoDAssets::GamePackageCache->Exists(Mip.HashID)) continue;
                Size = Mip.Size;
                Width = I.LoadedMipWidth >> (I.GfxMipMaps - M - 1), Height = I.LoadedMipHeight >> (I.GfxMipMaps - M - 1);
            }
            // (the sRGB BC formats are written as their UNORM twins, the same size)
            W = Size ? DiskGame::Sizes::ImageWeight(std::max(1u, Width), std::max(1u, Height), I.ImageFormat, 1, 1)
                     : DiskGame::Sizes::ImageWeight(I.LoadedMipSize, I.LoadedMipWidth, I.LoadedMipHeight);
        }
        // a hash field's name: the asset name index, else the string hashes
        std::string HashName(uint64_t Hash) const override
        {
            static const WraithNameIndex Strings = [] {
                WraithNameIndex I;
                I.LoadIndex((fs::path(FileSystems::GetApplicationPath()) / "package_index\\fnv1a_string.wni").string());
                return I;
            }();
            const auto& Assets = GameBlackOpsCW::AssetNameCache.NameDatabase;
            if (const auto It = Assets.find(Hash); It != Assets.end()) return It->second;
            if (const auto It = Strings.NameDatabase.find(Hash); It != Strings.NameDatabase.end()) return It->second;
            return std::string();
        }
        uint64_t HashBits() const override { return HashMask; }
        // localizeentry (0x10): the text at 0, encrypted as the zone's strings, the key's 60-bit
        // hash at 8 (named when an index knows it, else localize_<hex>). The cipher table is loaded
        // here too: a run of localized strings alone never serves the zone (Handlers).
        const char* LocalizeType() const override { return "localizeentry"; }
        void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const override
        {
            std::string Error;
            if (!CipherTable(Error) || !ColdWar::DecryptString(StringAt(PointerAt(Pos)), Text)) Text.clear();
            const uint64_t Hash = At<uint64_t>(Image(), Pos + 8) & HashMask;
            Key = HashName(Hash);
            if (Key.empty()) Key = std::format("localize_{:x}", (unsigned long long)Hash);
        }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("T9"); }
        // bone and notetrack names: the zone's own string table, decrypted (the base's SlotString
        // reaches the zone served, opened or resumed)
        VirtualGameSession::Handlers Handlers() override
        {
            static std::once_flag Setup;
            std::call_once(Setup, []() { GameBlackOpsCW::PerformInitialSetup(); });
            if (!SlotsRead)
            {
                Slots = ZoneStrings(Zone());
                SlotsRead = true;
            }
            return { SlotString, GameBlackOpsCW::LoadXImage };
        }

        // the 60-bit hash at the asset's first field (an XAnim's at 0x70: its first field is 0),
        // named from the index when known
        std::string AssetName(Kind K, int64_t Pos) const override
        {
            const int64_t At0 = K == Kind::Anim ? (int64_t)offsetof(BOCWXAnim, NamePtr) : 0;
            const uint64_t Hash = At<uint64_t>(Image(), Pos + At0) & HashMask;
            const auto Found = GameBlackOpsCW::AssetNameCache.NameDatabase.find(Hash);
            // fnv1a_xanims.wni holds 8 strings that only collide with an anim's hash (material and
            // sound paths, "mc/mtl_uicon_/env/env_rain_drainage...rr75_grating_frame_o"): an anim
            // name is letters, digits and '_', anything else is not its name
            const auto AnimName = [](const std::string& S) {
                return std::all_of(S.begin(), S.end(), [](unsigned char C) { return std::isalnum(C) || C == '_'; });
            };
            if (Found != GameBlackOpsCW::AssetNameCache.NameDatabase.end() && (K != Kind::Anim || AnimName(Found->second)))
                return Found->second;
            const char* Prefix = K == Kind::Model ? "xmodel" : K == Kind::Anim ? "xanim" : K == Kind::Image ? "ximage"
                               : K == Kind::Script ? "script" : K == Kind::Fx ? "fx" : K == Kind::Rawfile ? "rawfile"
                               : K == Kind::Data ? "stringtable" : K == Kind::Sound ? "xsound" : "asset";
            return std::format("{}_{:x}", Prefix, (unsigned long long)Hash);
        }
        // a name-only header (a model with no skeleton and no LOD): another zone defines it
        bool IsReference(Kind K, const std::string& Name, int64_t Pos) const override
        {
            if (K == Kind::Model)
                return At<uint64_t>(Image(), Pos + offsetof(BOCWXModel, XSkeletonPtr)) == 0 &&
                       At<uint64_t>(Image(), Pos + offsetof(BOCWXModel, ModelLodPtrs)) == 0;
            // an anim with no bones, no data and no streamkey: only its name (4 745 of mp_common's 5 790)
            if (K == Kind::Anim)
                return At<uint64_t>(Image(), Pos + offsetof(BOCWXAnim, BoneIDsPtr)) == 0 &&
                       At<uint64_t>(Image(), Pos + offsetof(BOCWXAnim, DataBytePtr)) == 0 &&
                       At<uint64_t>(Image(), Pos + offsetof(BOCWXAnim, StreamKeyPtr)) == 0 &&
                       At<uint16_t>(Image(), Pos + offsetof(BOCWXAnim, TotalBoneCount)) == 0;
            if (K == Kind::Script) return Off(PointerAt(Pos + 8)) < 0 || At<uint32_t>(Image(), Pos + 0x10) == 0;
            // a rawfile or a string table whose data another zone holds
            if (K == Kind::Rawfile) return Name.empty() || (At<uint32_t>(Image(), Pos + 8) != 0 && Off(PointerAt(Pos + 0x10)) < 0);
            if (K == Kind::Data)
                return Name.empty() || ((uint64_t)At<uint32_t>(Image(), Pos + 8) * At<uint32_t>(Image(), Pos + 0xc) != 0 && Off(PointerAt(Pos + 0x18)) < 0);
            // an effect without elements here: only its name, another zone's (Treyarch::ReadEffect's header)
            if (K == Kind::Fx)
                return Name.empty() || At<uint16_t>(Image(), Pos + 0x1c) + At<uint16_t>(Image(), Pos + 0x1e) + At<uint16_t>(Image(), Pos + 0x20) == 0;
            return Name.empty();
        }


        // The camo kind (ColdWarZone::ExportCamos): one JSON per camo the zone's weaponcamo assets
        // hold, its images by the image kind; the install index lists them (DefinesAt)
        void ExportCamos(const Context& C, Totals& T);
        // what the zone says of its camos (ReadCamos): camo number -> its camo materials (each one's
        // position, the weapon families using it), its item's fields, its name, the localize hashes
        // of its display name and group name (0 for none)
        struct CamoUse
        {
            int64_t Pos = -1;
            std::set<uint64_t> Families;
        };
        struct CamoFacts
        {
            uint32_t Number = 0;
            uint64_t Bundle = 0;   // its item's scriptbundle hash, 0 for none
            std::map<std::string, CamoUse> Materials;
            std::set<uint64_t> Families;
            nlohmann::ordered_json Item;
            std::string Name;      // the item's name, else camo_<n>: what the index lists
            uint64_t DisplayName = 0, GroupName = 0;
        };
        // (read once)
        const std::vector<CamoFacts>& ReadCamos() const;
        mutable std::optional<std::vector<CamoFacts>> CamosRead;
        mutable std::mutex CamosLock;
        // a weaponcamo record as read: the places of the base material, the camo material and the record's own mask
        struct CamoRecord
        {
            int64_t Base = -1, Material = -1, Mask = -1;
            float Translation[2]{}, Scale[2]{}, Rotation = 0, NormalBlend = 0, GlossBlend = 0;
        };
        // camo number -> its records in each weapon family (read once)
        const std::map<uint32_t, std::vector<std::vector<CamoRecord>>>& CamoRecords() const;
        mutable std::optional<std::map<uint32_t, std::vector<std::vector<CamoRecord>>>> RecordsRead;
        // a material as the model reader names it
        static std::string LiveMaterialName(uint64_t Hash);
        // whether a material's image of this semantic is opaque all over (by the image's place, each decoded once)
        bool ImageOpaque(uint64_t Material, uint32_t Semantic);
        std::map<uint64_t, bool> OpaqueRead;
        // the install's camos, whichever zone this is; one of them as the zone's models wear it
        std::shared_ptr<const Treyarch::CamoBook> Camos();
        std::unique_ptr<ColdWarCamos::Wear> Worn(std::shared_ptr<const Treyarch::CamoBook> Book, const Treyarch::CamoPart::Camo& Camo, std::string Display);
        std::optional<std::unordered_map<std::string, uint64_t>> ImagesHere;   // the images it defines, where they are served

    public:
        // the game and options it was opened with (ColdWarGame::Open): the install index its camos'
        // display names are read from
        const DiskGame::IDiskGame* Owner = nullptr;
        DiskGame::ExportOptions Options;
        // The camos of the install (Treyarch::CamoBook), on the weapons of this zone; what it says of them itself
        std::shared_ptr<const Materials::ICamo> CamoNamed(const std::string& Name) override;
        std::vector<CamoChoice> CamosOf(const std::string& Model) override;
        Treyarch::CamoPart OwnCamos() override;
        Treyarch::CamoPart::Look LookOf(const Treyarch::CamoPart::Material& M, uint32_t Camo) const override;

    protected:
        // its camos' display names and group names, in the language zones of it and core_common
        // (fr_core_common, the install index's labels)
        void Labels(std::vector<LabelAsk>& Out) const override
        {
            const std::string Stem = fs::path(Name()).stem().string();
            for (const auto& K : ReadCamos())
                for (const auto& [H, Role] : { std::pair<uint64_t, const char*>{ K.DisplayName, "name" }, { K.GroupName, "group" } })
                {
                    if (H == 0) continue;
                    // the key as LocalizeEntry names it: its name when known, else localize_<hash>
                    std::vector<std::string> Keys{ std::format("localize_{:x}", (unsigned long long)H) };
                    if (const std::string Key = HashName(H); !Key.empty()) Keys.insert(Keys.begin(), Key);
                    Out.push_back({ { Kind::Camo, K.Name }, Role, std::move(Keys), { Stem, "core_common" } });
                }
        }

    protected:
        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;
        void CompleteMapMaterials(Maps::MapScene& Scene) override
        {
            Treyarch::SkyOfModel(Scene, [](const std::string& Techset) -> const Materials::Recipe* {
                static const std::string Prefix = "xtechset_";
                if (Techset.rfind(Prefix, 0) != 0) return nullptr;
                return Materials::ShadingRecipe("t9", std::format("{:#x}", std::stoull(Techset.substr(Prefix.size()), nullptr, 16) & 0x0FFFFFFFFFFFFFFFull));
            });
        }
        // the entitylist as the map_ents text ("" without one), a brush entity naming its brush model ("*N")
        std::string EntityString();
        // whether an image has pixels: mip levels, or none but a loaded one (the engine's 8x8 built-ins
        // of core_bootstrap and core_common: $white_diffuse, $identitynormalmap); a name-only header has neither
        bool HoldsPixels(int64_t Pos) const
        {
            return At<uint8_t>(Image(), Pos + offsetof(BOCWGfxImage, GfxMipMaps)) != 0 ||
                   (At<uint32_t>(Image(), Pos + offsetof(BOCWGfxImage, LoadedMipSize)) != 0 && Off(PointerAt(Pos + offsetof(BOCWGfxImage, LoadedMipPtr))) >= 0);
        }
        // Each image of the zone with pixels (HoldsPixels), named as the
        // materials name it, decoded by the live reader; identical names written once
        // Without --install (no packages) an image whose pixels are all streamed (its loaded mip's
        // pointer, 0x28, lands in no block: every image of core_bootstrap (43) and mp_sm_central
        // (1 473), 2026-12-17) is left out and told once, not written as a bare DDS header
        void ExportImages(const Context& C, Totals& T)
        {
            ImageList L;
            size_t NotInstalled = 0;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "image") || !HoldsPixels(I.Pos)) continue;
                if (ZonePackages() == nullptr && Off(PointerAt(I.Pos + offsetof(BOCWGfxImage, LoadedMipPtr))) < 0)
                {
                    NotInstalled += C.Wants(Kind::Image, AssetName(Kind::Image, I.Pos)) ? 1 : 0;
                    continue;
                }
                L.Order.push_back(I.Pos);
            }
            if (NotInstalled > 0)
                T.Fail(Name(), Kind::Image, "", std::to_string(NotInstalled) + " images not written: their pixels are in the install's packages, add --install <Black Ops Cold War folder>");
            L.KeyOf = [this](int64_t Pos, const std::string& Extension) {
                ExportWriters::ContentKey Key;
                return Key.Mix(At<uint64_t>(Image(), Pos) & HashMask).Mix(Extension).Key();
            };
            // a normal map (its semantic, u8 at 0xb4: 4) read as one, its Z rebuilt when
            // "patchnormals" is on (X in red, Y in green, blue not its Z: 0-40). Measured over
            // mp_apocalypse (2026-11-12): the 29 images its first 40 models' materials use as normal
            // map are semantic 4 and BC7 UNORM, no other one is; the semantic, not the format, as
            // for BO3 and BO4, whose BC7 UNORM also holds masks and proxy albedos
            L.Decode = [this](int64_t Pos, const std::string& Name) {
                const auto Usage = At<uint8_t>(Image(), Pos + ImageSemantic) == NormalMapSemantic ? ImageUsageType::NormalMap : ImageUsageType::DiffuseMap;
                return GameBlackOpsCW::LoadXImage(XImage_t(Usage, 0, Live().Addr((uint64_t)Pos), Name));
            };
            L.OnePerName = true;
            ExportImageList(C, T, L);
        }

        // A sound_asset's format the export reads as a sound: 13, Opus. (11, ADM3, goes to ExportAdm3, not
        // listed by TellSoundHeaders: a format added here is, as what it hands WriteSound, else as Opus.)
        static bool SoundFormatRead(uint8_t Format) { return Format == 13; }

        // Each sound_asset (0x58: frame count u32 8, rate index u8 0xc, channels u8 0xd, format u8 0xf)
        // with data: a package key at 0x38 or a streamkey at 0x40 (none: a name-only header, another
        // zone defines it), named by its 60-bit hash. Format 13 is Opus (the live ReadXSound); 11 is
        // an "ADM3" engine model (rev/ vehicles, frame count 1): its recordings and tables (Adm3.h).
        void ExportSounds(const Context& C, Totals& T)
        {
            constexpr int64_t Frames = 8, Format = 0xf, PackageKey = 0x38, StreamKey = 0x40;
            constexpr uint8_t Adm3Format = 11;
            std::vector<IwctxReaders::SoundEntry> Found;
            std::vector<int64_t> Where;   // Found's sound_assets
            std::set<std::string> Adm3Done;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "sound_asset")) continue;
                if (At<uint64_t>(Image(), I.Pos + PackageKey) == 0 && Off(PointerAt(I.Pos + StreamKey)) < 0)
                {
                    Counter("sounds_references")++;
                    continue;
                }
                if (At<uint8_t>(Image(), I.Pos + Format) == Adm3Format)
                {
                    ExportAdm3(C, T, I.Pos, Adm3Done);
                    continue;
                }
                if (!SoundFormatRead(At<uint8_t>(Image(), I.Pos + Format)))
                {
                    Counter(std::format("sounds_format_{}_unread", At<uint8_t>(Image(), I.Pos + Format)))++;
                    continue;
                }
                Found.push_back({ AssetName(Kind::Sound, I.Pos), Live().Addr((uint64_t)I.Pos), 0, At<uint32_t>(Image(), I.Pos + Frames) });
                Where.push_back(I.Pos);
                if (Found.back().Full.rfind("xsound_", 0) != 0) Counter("sounds_named")++;
            }
            if (C.OnSoundHeader) TellSoundHeaders(C, T, Found, Where);
            else IwctxReaders::ExportSounds(C, T, Name(), Found);
        }
        // A format 11 sound_asset: its ADM3 engine model (Adm3.h) written by name, once
        void ExportAdm3(const Context& C, Totals& T, int64_t Pos, std::set<std::string>& Done)
        {
            auto& Kt = T.Kinds[Kind::Sound];
            const std::string Full = AssetName(Kind::Sound, Pos);
            if (!C.Wants(Kind::Sound, Full) || !Done.insert(Full).second) return;
            Kt.Seen++;
            std::unique_ptr<uint8_t[]> Data;
            size_t Offset = 0, Size = 0;
            uint32_t Held = 0;
            const fs::path Dir = fs::path(C.KindDir(Kind::Sound)) / fs::path(Full).parent_path();
            if (GameBlackOpsCW::ReadSoundObject(Live().Addr((uint64_t)Pos), Data, Offset, Size, &Held) &&
                Adm3::Write(Data.get(), Held, Dir, ExportNaming::SafeFileName(fs::path(Full).stem().string()), T.Counters))
                Kt.Written++;
            else
                T.Fail(Name(), Kind::Sound, Full, "format 11 (ADM3): its object not read");
        }

        // A dry run (Context::OnSoundHeader): each sound ExportSounds would hand WriteSound, from its
        // sound_asset and the package table alone, nothing read from the packages. Its data: the
        // .xsub object the key at 0x38 names (its packets {u32 size, packet}, padded), else the
        // streamkey's (0x40): in the zone when its flags have 2, else the object its key at 8 names,
        // both behind a 0x120-byte header. A sound whose object is not in the table, or with no
        // channel, is not told (ReadXSound would give nothing): counted sounds_header_no_data.
        // (2026-11-11, the 540 zones: the same 141 180 sounds as the dry run that read them, the
        // header's frame count what the WAV holds for all 2 837 of core_common and 151 of mp_apocalypse)
        void TellSoundHeaders(const Context& C, Totals& T, const std::vector<IwctxReaders::SoundEntry>& Found, const std::vector<int64_t>& Where)
        {
            constexpr int64_t RateIndex = 0xc, Channels = 0xd, PackageKey = 0x38, StreamKey = 0x40;
            constexpr int64_t KeyOfPackage = 8, KeyBytes = 0x30, KeyFlags = 0x37, KeyInZone = 2, KeyHeader = 0x120;
            T.Counters["sound_headers"] = 1;
            const CoDPackageCache* P = ZonePackages();
            const auto Stored = [P](uint64_t Key, uint64_t& Bytes) {
                PackageCacheObject O;
                if (P == nullptr || Key == 0 || !P->Find(Key, O)) return false;
                Bytes = O.CompressedSize;
                return true;
            };
            std::set<std::string> Done;
            for (size_t N = 0; N < Found.size(); N++)
            {
                const auto& E = Found[N];
                if (!C.Advance(N, Found.size(), E.Full)) break;
                if (!C.Wants(Kind::Sound, E.Full) || !Done.insert(E.Full).second) continue;
                const int64_t Pos = Where[N];
                const uint64_t Key = At<uint64_t>(Image(), Pos + PackageKey);
                uint64_t Bytes = 0;
                bool Has = false;
                if (Key != 0) Has = Stored(Key, Bytes);
                else if (const int64_t Info = Off(PointerAt(Pos + StreamKey)); Info >= 0 && Info + KeyFlags < (int64_t)Image().size())
                {
                    if (At<uint8_t>(Image(), Info + KeyFlags) & KeyInZone) Bytes = At<uint32_t>(Image(), Info + KeyBytes), Has = Bytes != 0;
                    else Has = Stored(At<uint64_t>(Image(), Info + KeyOfPackage), Bytes);
                    // (a package object stored compressed may hold fewer bytes than its header: kept as it is)
                    if (Bytes > KeyHeader) Bytes -= KeyHeader;
                }
                const uint8_t Count = At<uint8_t>(Image(), Pos + Channels);
                if (!Has || Bytes == 0 || Count == 0)
                {
                    Counter("sounds_header_no_data")++;
                    continue;
                }
                const fs::path Full(E.Full);
                DiskGame::SoundHeader H;
                // (the file the export writes, under sounds/, without its extension)
                H.Name = (Full.parent_path() / ExportNaming::SafeFileName(Full.stem().string())).make_preferred().string();
                H.Is = DiskGame::SoundHeader::Form::Opus;
                H.Stored = Bytes;
                H.Rate = GetFrameRate(At<uint8_t>(Image(), Pos + RateIndex));
                H.Channels = Count;
                H.Frames = E.Frames;
                T.Kinds[Kind::Sound].Seen++;
                C.OnSoundHeader(H);
            }
        }

        // with the images it holds (the install index then finds a map's textures in the zone
        // defining them) and its camos (ReadCamos: camo_mastery_mp_gold; their display names are
        // the index's labels, Labels)
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            ZonekitZone::DefinesAt(Out);
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "image") && HoldsPixels(I.Pos))
                    Out.push_back({ { Kind::Image, AssetName(Kind::Image, I.Pos) }, I.Pos });
            std::set<std::string> Seen;
            for (const auto& K : ReadCamos())   // no resume point (-1): a camo asked reads the zone whole
                if (Seen.insert(ExportNaming::Lower(K.Name)).second) Out.push_back({ { Kind::Camo, K.Name }, -1 });
        }
        // its sounds, which the install index has from TellSoundHeaders (ExportSounds' own, references left out)
        void SoundsAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            constexpr int64_t PackageKey = 0x38, StreamKey = 0x40;
            std::set<std::string> Done;   // (the same name again: the first is exported)
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "sound_asset") && (At<uint64_t>(Image(), I.Pos + PackageKey) != 0 || Off(PointerAt(I.Pos + StreamKey)) >= 0))
                    if (const std::string Full = AssetName(Kind::Sound, I.Pos); Done.insert(Full).second)
                        Out.push_back({ { Kind::Sound, IwctxReaders::SoundFileOf(Full) }, I.Pos });
        }
        // (+sounds2: its sounds listed and weighed from their headers, TellSoundHeaders, in every
        // zone; its camos: ZonekitZone::IndexKey's)
        std::string IndexKey() const override { return ZonekitZone::IndexKey() + "+images2+anims1+sounds2"; }

        // The array an instance read inline (an ARRAY row the walk does not link): its read of
        // Count records of Size bytes, -1 when none
        int64_t InlineArray(int64_t Pos, uint64_t Count, int64_t Size) const;
        // the places of all its reads of so many bytes, in order
        std::vector<int64_t> InlineReads(int64_t Pos, int64_t Bytes) const;
        // a streamkey's data from the .xsub packages (the key at the streamkey's 8), decompressed
        static bool ReadStreamed(uint64_t Key, std::vector<uint8_t>& Out)
        {
            if (Key == 0 || CoDAssets::GamePackageCache == nullptr) return false;
            uint32_t Size = 0;
            auto Data = CoDAssets::GamePackageCache->ExtractPackageObject(Key, Size);
            if (Data == nullptr || Size == 0) return false;
            Out.assign(Data.get(), Data.get() + Size);
            return true;
        }
        // An image's pixels as they are stored, whatever their format (a terrain's drawn bits are R32_UINT, which
        // LoadXImage does not write): its largest mip the packages hold, else the one in the zone
        bool ImagePixels(int64_t Pos, std::vector<uint8_t>& Out, uint32_t& Width, uint32_t& Height)
        {
            const auto Info = At<BOCWGfxImage>(Image(), Pos);
            const int64_t Table = Off(PointerAt(Pos + offsetof(BOCWGfxImage, GfxMipsPtr))), Loaded = Off(PointerAt(Pos + offsetof(BOCWGfxImage, LoadedMipPtr)));
            uint64_t Hash = 0;
            uint32_t Size = 0;
            for (uint32_t M = 0; Table >= 0 && M < Info.GfxMipMaps; M++)
            {
                const auto Mip = At<BOCWGfxMip>(Image(), Table + (M * (int64_t)sizeof(BOCWGfxMip)));
                if (Mip.Size <= Size || Mip.HashID == 0 || CoDAssets::GamePackageCache == nullptr || !CoDAssets::GamePackageCache->Exists(Mip.HashID)) continue;
                Size = Mip.Size, Hash = Mip.HashID;
                Width = Info.LoadedMipWidth >> (Info.GfxMipMaps - M - 1), Height = Info.LoadedMipHeight >> (Info.GfxMipMaps - M - 1);
            }
            if (Hash != 0) return ReadStreamed(Hash, Out);
            if (Loaded < 0 || Info.LoadedMipSize == 0 || Loaded + (int64_t)Info.LoadedMipSize > (int64_t)Image().size()) return false;
            Width = Info.LoadedMipWidth, Height = Info.LoadedMipHeight;
            const auto* From = Image().data() + Loaded;
            Out.assign(From, From + Info.LoadedMipSize);
            return true;
        }
        // the district's static models, from its streamed data when the zone holds it
        void AddDistrictModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, ByteView Img,
                               int64_t Data, uint32_t Size, const std::unordered_map<uint64_t, uint64_t>& ModelsByHash,
                               const Maps::SplineBuffers& Splines);

    private:
        bool SlotsRead = false;
        Treyarch::MeshesElsewhere Meshes{ MeshPlaces() };   // the meshes other zones define (LoadMeshesElsewhere)
        // the material headers other zones define, and the zones their books come from
        Treyarch::MaterialsElsewhere CommonMaterials{ {}, [this] { return NextBook(); } };
        std::optional<std::vector<std::string>> BookZones;
        size_t BookAt = 0;
        std::vector<std::string> BooksUnread;
        std::optional<CoDAssets::Scoped<decltype(GameBlackOpsCW::MaterialsElsewhere)>> MaterialsServed;

        // from the opening on, not only once another zone's meshes are loaded: a zone whose meshes are
        // all its own has material headers too
        void Fixups() override { Served(true); }
        void Served(bool On) override
        {
            MaterialsServed.reset();
            if (!On) return;
            Meshes.Serve();
            // a material header takes its images, technique set and constants from the zone defining it
            MaterialsServed.emplace(GameBlackOpsCW::MaterialsElsewhere,
                                    [this](uint64_t Hash, Treyarch::MaterialElsewhere& Out) { return CommonMaterials.Find(Hash, Out); });
        }
        void TellBooksUnread(Totals& T, Kind K)
        {
            for (const auto& Why : BooksUnread) T.Fail(Name(), K, "", Why);
            BooksUnread.clear();
        }
        // where the common zones' books are kept (materials, meshes)
        std::string BookDir() const { return !Options.Cache.empty() ? Options.Cache : (fs::temp_directory_path() / "greyhound_t9mat").string(); }
        // The next common zone's material book, read when a header is in none of those before; null when
        // there is none left. Each zone is read once per install and kept in BookDir.
        std::shared_ptr<const Treyarch::MaterialBook> NextBook()
        {
            if (Options.ZoneAlone) return nullptr;
            if (!BookZones) BookZones = CommonZones(true);
            while (BookAt < BookZones->size())
            {
                const std::string& Ff = (*BookZones)[BookAt++];
                std::string Error;
                if (auto Book = Treyarch::BookOf(GameBlackOpsCW::MaterialPlaces(), Ff, BookDir(), true, Error)) return Book;
                BooksUnread.push_back("the materials of " + fs::path(Ff).stem().string() + " not read: " + Error);
            }
            return nullptr;
        }
        // xmodelmesh (f1beadf0, 0x40) and the mesh info it points to (f1beb750, 0x1d0 bytes): its vertex
        // buffer at 0x20 (u32 size 0x28), its blend shapes' names at 0x1b8, {name, index} pairs at 0x1c0
        // and {offset, count} at 0x1c8, u32 0x1ac + u32 0x1b0 of each
        static Treyarch::MeshLayout MeshPlaces()
        {
            Treyarch::MeshLayout L;
            L.ModelLods = offsetof(BOCWXModel, ModelLodPtrs), L.ModelLodCount = offsetof(BOCWXModel, NumLods);
            L.LodSize = sizeof(BOCWXModelLod), L.Surfaces = offsetof(BOCWXModelLod, XSurfacePtr), L.SurfaceCount = offsetof(BOCWXModelLod, NumSurfs);
            L.SurfaceSize = sizeof(BOCWXModelSurface), L.Info = offsetof(BOCWXModelLod, XModelMeshPtr);
            L.InfoSize = 0x1d0, L.Buffer = 0x20, L.BufferSize = 0x28;
            L.ShapeCount = 0x1ac, L.ShapeCount2 = 0x1b0, L.Shapes = 0x1c0, L.ShapeData = 0x1c8, L.ShapeNames = 0x1b8;
            return L;
        }
        // the zones that define the meshes and the materials the headers name, core_common first (all but 3 of the 118
        // checked over 8 zones), then the zone a ww_ one goes with (ww_zm_silver: zm_silver), then the
        // mode's common zone, then core_bootstrap
        // Materials: then the companions (ww_) of the zone, of core_common and of the mode's, which define what
        // the zones without the prefix only name (565 of the 929 headers left are in ww_core_common)
        std::vector<std::string> CommonZones(bool Materials = false) const
        {
            const std::string S = ExportNaming::Lower(fs::path(FastFilePath()).stem().string());
            std::vector<std::string> Names = { "core_common" };
            if (S.rfind("ww_", 0) == 0 && S != "ww_core_common") Names.push_back(S.substr(3));
            for (const std::string Mode : { "zm_", "mp_", "wz_", "cp_" })
                if (S.rfind(Mode, 0) == 0 || S.find("_" + Mode) != std::string::npos) Names.push_back(Mode + "common");
            Names.emplace_back("core_bootstrap");
            if (Materials)
            {
                std::vector<std::string> Companions = { "ww_" + S };
                for (const std::string& N : Names)
                    if (N.rfind("ww_", 0) != 0 && N != "core_bootstrap" && "ww_" + N != S) Companions.push_back("ww_" + N);
                Names.insert(Names.end(), Companions.begin(), Companions.end());
            }
            std::vector<std::string> Out;
            for (const std::string& N : Names)
                if (N != S)
                    if (std::string Ff = TreyarchPackages::CommonZoneFile(FastFilePath(), N, ZonePackages(), FastFileDir(Options)); !Ff.empty())
                        Out.push_back(std::move(Ff));
            return Out;
        }
        // The meshes the models to export name and another zone defines, as Black Ops 4's
        // (TreyarchMeshes.h): 217 models over 12 zones. A model left without fails
        // (GameBlackOpsCW::LoadXModel). The models wanted; all of them for a map, or when bodies are
        // joined with their heads.
        void LoadMeshesElsewhere(const Context& C, Totals& T, Kind K)
        {
            if (ZonePackages() == nullptr || Options.ZoneAlone) return;
            const bool Every = K == Kind::Map || DiskGame::CharacterHeads.Of(C.Settings) != "off";
            Treyarch::MeshesElsewhere::User U;
            U.Image = Image(), U.Origin = Live().Origin();
            U.Profile = Profile(), U.DerefAssetPointers = DerefAssetPointers();
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, ModelType()) && (Every || C.Wants(Kind::Model, AssetName(Kind::Model, I.Pos)))) U.Models.push_back(I.Pos);
            U.CommonZones = [this] { return CommonZones(); };
            U.BookDir = BookDir();
            U.StringTable = [this](ByteView Zone) { return ZoneStrings(Zone); };
            // the blend shapes' names, after this zone's own strings
            U.Intern = [this](std::string Text) {
                Slots.push_back(std::move(Text));
                return (uint32_t)(Slots.size() - 1);
            };
            U.Poke = [this](uint64_t Field, uint64_t Address) { Live().Poke(Field, Address); };
            U.ServeAgain = [this] { Served(true); };
            U.Fail = [&](const std::string& Zone, const std::string& Why) { T.Fail(Name(), K, "", "the models' meshes in " + Zone + " not read: " + Why); };
            const auto [Asked, Missing] = Meshes.Load(U);
            if (Asked != 0) Counter("model_meshes_elsewhere") += Asked;
            if (Missing != 0) Counter("model_meshes_in_no_common_zone") += Missing;
        }

        // a reference to an asset pointer names the pointer, which the game reads (resolve_asset 0xc980040); which
        // references are an asset's: the profile's both_marker_assets
        bool DerefAssetPointers() const override { return true; }
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }

        // the string cipher's table, in the t9 profile's folder, read once (StringCipher.h)
        bool CipherTable(std::string& Error) const
        {
            const auto* Tables = ExportWriters::ZoneProfile(Profile(), Error);
            return Tables != nullptr && ColdWar::LoadStringCipher(Tables->Profile.Dir, Error);
        }

        // The zone's string table: the count at 0, then after the 0x28 header
        // one 8-byte slot per string, 0 or -1, and the text of each -1 slot in order, encrypted
        // (StringCipher.h); one the table cannot decrypt is left empty, counted
        std::vector<std::string> ZoneStrings(ByteView Zone)
        {
            if (Zone.size() < 0x28) return {};
            const int32_t Count = At<int32_t>(Zone, 0);
            if (At<uint64_t>(Zone, 8) == 0 || Count <= 0 || 0x28 + (size_t)Count * 8 > Zone.size()) return {};
            auto Strings = InlineStrings(Zone, 0x28, (uint64_t)Count, 8, ~0ull);
            std::string Error;
            if (!CipherTable(Error))
            {
                Counter("strings_no_cipher_table") += Strings.size();
                return {};
            }
            for (auto& S : Strings)
                if (!ColdWar::DecryptString(S, S))
                {
                    Counter("strings_undecrypted")++;
                    S.clear();
                }
            return Strings;
        }
    };

    // The level (the t9 tables). GfxWorld (gfx_map, 0x1f28): its name string at 8, the surface
    // count at 0x10; GfxWorldDraw at 0xd0 (vertex count +0x10, positions +0x18 (12 bytes), vertex
    // data +0x38 (20 bytes: Treyarch::WorldVertices), index count +0x58, u16 indices +0x60); the
    // brush models at 0x178/0x180 (80 bytes: surface count at 24, first surface at 28); at 0x1b0 the
    // static part (surfaces +0x200, 0x60 each as BO4's: first vertex 12, triangle count 38, first
    // index 40, the material 0x48). ComWorld (com_map): primary lights (0x2b0 each) count 0xc,
    // array 0x10. clip_map: dynamic models u16 0x58, list 0x60 (0x60 each: the definition at 0,
    // a quaternion at 8, the origin at 24; the definition's model at 0xc8). Checked on
    // mp_sm_central's records.
    constexpr int64_t WorldName = 8, WorldSurfaceCount = 0x10, Draw = 0xd0, WorldBrushCount = 0x178, WorldBrushes = 0x180, WorldLighting = 0x1d18;
    constexpr int64_t WorldSurfaces = 0x1b0 + 0x200, WorldSplines = 0x1b0 + 0x298, WorldSplineSegments = 0x1b0 + 0x2a8;
    constexpr int64_t ComLightCount = 0xc, ComLights = 0x10, LightSize = 0x2b0;
    constexpr int64_t ClipDynCount = 0x58, ClipDyns = 0x60, DynSize = 0x60, DynDefModel = 0xc8;
    // districts (0x60): the district count u64 at 0x40, the districts inline (0x88 each), each
    // with ten streamkey assets from 0x38, its static models' at 0x68. A streamkey (0x38): its
    // data at 0x20, u32 size at 0x30, in the zone when its flags (u8 0x37) have bit 2; else in the
    // .xsub packages, the package key at 8 (the zone file holds it; checked on every streamed
    // district of mp_echelon, zm_silver, wz_forest: each key is in the packages). The data is the
    // same whether in the zone or streamed: 0x100 bytes the game fills at load, then the record.
    constexpr int64_t DistrictCount = 0x40, DistrictSize = 0x88, DistrictStaticModels = 0x68;
    constexpr int64_t KeyPackage = 8, KeyData = 0x20, KeySize = 0x30;
    // The static models' data (measured on mp_sm_central, 3 490 models): the first model's number
    // over the map's districts u32 at 0x108 (district 1 of mp_echelon: 35 901, district 0's count),
    // the count u32 at 0x10c, then from 0x130 a 64-byte record per model (its 60-bit model hash at
    // 0x10, a u32 at 0x18, at 0x1c mostly the number of a district without static models, -1 none: zm_silver's
    // records hold 0-10 for its eleven such districts) and after them a 64-byte placement per model,
    // in the same order (a quaternion, the origin at 16, the scale at 28, its bounds, its own index
    // at 0x38: the record pairs with it when it is the record's number, checked on every record of
    // mp_sm_central, mp_echelon, zm_silver, wz_forest)
    constexpr int64_t SModelDataCount = 0x10c, SModelRecords = 0x130, SModelRecordSize = 64, SModelHash = 0x10;
    constexpr int64_t SModelSpline = 0x28;   // a model's number among the map's spline models (gfx_map's buffers), u32, -1: none
    constexpr int64_t PlacementSize = 64, PlacementOrigin = 16, PlacementScale = 28, PlacementIndex = 0x38;
    // entitylist (0x18): the entity count u32 at 8, the entities inline (Treyarch::EntityText), an
    // entity's brush model (the clip map's partition, -1: none) i32 at 0x10 (Treyarch::EntityText)
    constexpr int64_t EntityCount = 8, EntitySize = 0x30;

    std::vector<int64_t> ColdWarZone::InlineReads(int64_t Pos, int64_t Bytes) const
    {
        std::vector<int64_t> Out;
        for (const auto& I : Walk().Instances)
        {
            if (I.Pos != Pos) continue;
            for (uint32_t R = I.FirstRead; R < I.EndRead && R < Walk().Reads.size(); R++)
                if (Walk().Reads[R] == Bytes) Out.push_back(Walk().ReadPos[R]);
            if (!Out.empty()) break;
        }
        return Out;
    }

    int64_t ColdWarZone::InlineArray(int64_t Pos, uint64_t Count, int64_t Size) const
    {
        for (const auto& I : Walk().Instances)
        {
            if (I.Pos != Pos) continue;
            for (uint32_t R = I.FirstRead; R < I.EndRead && R < Walk().Reads.size(); R++)
                if (Walk().Reads[R] == (int64_t)Count * Size) return Walk().ReadPos[R];
            break;
        }
        return -1;
    }

    void ColdWarZone::AddDistrictModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, ByteView Img,
                                        int64_t Data, uint32_t Size, const std::unordered_map<uint64_t, uint64_t>& ModelsByHash,
                                        const Maps::SplineBuffers& Splines)
    {
        const uint32_t Count = At<uint32_t>(Img, Data + SModelDataCount);
        const int64_t Places = SModelRecords + (int64_t)Count * SModelRecordSize;
        if (Count == 0 || Places + (int64_t)Count * PlacementSize > (int64_t)Size)
        {
            Counter("map_districts_unread")++;
            return;
        }
        for (uint32_t K = 0; K < Count; K++)
        {
            const int64_t Rec = Data + SModelRecords + (int64_t)K * SModelRecordSize, Place = Data + Places + (int64_t)K * PlacementSize;
            if (At<uint32_t>(Img, Place + PlacementIndex) != K)
            {
                Counter("map_smodels_unread")++;
                continue;
            }
            const auto Found = ModelsByHash.find(At<uint64_t>(Img, Rec + SModelHash) & HashMask);
            if (Found == ModelsByHash.end())
            {
                Counter("map_smodels_not_in_zone")++;
                continue;
            }
            Maps::Instance In;
            In.Name = "smodel_" + std::to_string(Scene.StaticInstances.size() + Scene.SplinedInstances.size());
            In.Model = ModelAt(Found->second);
            float Q[4];
            for (int J = 0; J < 4; J++) Q[J] = At<float>(Img, Place + J * 4);
            Maps::AxisFromQuat(Q, In.Axis);
            for (int J = 0; J < 3; J++) In.Origin[J] = At<float>(Img, Place + PlacementOrigin + J * 4);
            In.Scale = At<float>(Img, Place + PlacementScale);
            Models.emplace(In.Model, Found->second);
            Treyarch::AddStaticModel(Scene, std::move(In), Img, Place, Splines, At<uint32_t>(Img, Rec + SModelSpline), UINT32_MAX);
        }
    }

    // Cold War's camos (graywolf-tools docs/games/T9.md, Camos): camo n is entry n - 1 of each
    // weaponcamo (0x20 {hash, u64 count 8, entries 0x10: -1 inline after it, 0x20 each {base
    // materials 0, images 8, records 0x10 of 0x40 {camo material 0}, u16 count 0x18}}); the camo
    // table (stringtable rows {id, "camo", item bundle hash}) names its item, a scriptbundle {name,
    // image (menu swatch), #b1337846 display name, #09801ce6 group name: localized hashes, their
    // texts in the language's zones, the install index's labels}.
    const std::vector<ColdWarZone::CamoFacts>& ColdWarZone::ReadCamos() const
    {
        const std::lock_guard<std::mutex> G(CamosLock);
        if (CamosRead) return *CamosRead;
        auto& Out = CamosRead.emplace();
        using Json = nlohmann::ordered_json;
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();
        std::string CipherError;
        const bool Cipher = CipherTable(CipherError);
        const auto& W = Walk();

        // the camos the weaponcamo assets hold: number -> its materials and the weapon families using them
        std::map<uint32_t, CamoFacts> All;
        for (const auto& I : W.Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "weaponcamo") || At<int64_t>(Img, I.Pos + 0x10) != -1) continue;
            const uint64_t Count = At<uint64_t>(Img, I.Pos + 8), Family = At<uint64_t>(Img, I.Pos) & HashMask;
            if (Count == 0 || Count > 4096 || I.Pos + 0x20 + (int64_t)Count * 0x20 > std::min(I.End, Size)) continue;
            for (uint64_t E = 0; E < Count; E++)
            {
                const int64_t Entry = I.Pos + 0x20 + (int64_t)E * 0x20;
                const uint16_t N = At<uint16_t>(Img, Entry + 0x18);
                const int64_t Records = Off(PointerAt(Entry + 0x10));
                if (N == 0 || Records < 0 || Records + (int64_t)N * 0x40 > Size) continue;
                for (uint16_t Q = 0; Q < N; Q++)
                {
                    const int64_t M = Off(PointerAt(Records + (int64_t)Q * 0x40));
                    if (M < 0) continue;
                    auto& K = All[(uint32_t)E + 1];
                    auto& U = K.Materials[NamedAsset("material", M)];
                    U.Pos = M;
                    U.Families.insert(Family);
                    K.Families.insert(Family);
                }
            }
        }
        if (All.empty()) return Out;

        // the camo table: camo number -> its item's bundle hash
        for (const auto& I : W.Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "stringtable")) continue;
            const uint32_t Cols = At<uint32_t>(Img, I.Pos + 8), Rows = At<uint32_t>(Img, I.Pos + 0xc);
            const int64_t Cells = Off(PointerAt(I.Pos + 0x18));
            if (Cols < 3 || Rows == 0 || Cells < 0 || Cells + (int64_t)Cols * Rows * 0x10 > Size) continue;
            for (uint32_t Row = 0; Row < Rows; Row++)
            {
                const int64_t Cell = Cells + (int64_t)Row * Cols * 0x10;
                const auto Type = [&](int K) { return At<uint8_t>(Img, Cell + K * 0x10 + 0xc); };
                if (Type(0) != 4 || Type(2) != 2 || (Type(1) >= 2 && Type(1) <= 8)) continue;
                const auto It = All.find(At<uint32_t>(Img, Cell));
                if (It == All.end() || It->second.Bundle != 0) continue;
                std::string Text;
                const std::string Raw = TextAt(Cell + 0x10);
                if (!(Cipher && ColdWar::DecryptString(Raw, Text))) Text = Raw;
                if (Text == "camo") It->second.Bundle = At<uint64_t>(Img, Cell + 0x20) & HashMask;
            }
        }

        // the camo items: the zone's scriptbundles by name hash, their fields
        std::unordered_map<uint64_t, const ZoneTables::ZoneResult::Instance*> Bundles;
        for (const auto& I : W.Instances)
            if (I.Parent < 0 && OwnerIs(I, "scriptbundle")) Bundles.emplace(At<uint64_t>(Img, I.Pos) & HashMask, &I);
        const std::vector<std::string> Own = SlotsRead ? std::vector<std::string>() : const_cast<ColdWarZone*>(this)->ZoneStrings(Zone());
        const std::vector<std::string>& Strings = SlotsRead ? Slots : Own;
        const Treyarch::BundleZone Z{ &Img, [this](uint64_t A) { return Off(A); },
                                      [&Strings](uint32_t I) { return I < Strings.size() ? Strings[I] : std::string(); },
                                      [this](uint64_t H) { return HashName(H); }, HashMask };
        for (auto& [Number, K] : All)
        {
            K.Number = Number;
            if (const auto It = Bundles.find(K.Bundle); K.Bundle != 0 && It != Bundles.end())
            {
                std::vector<std::pair<int64_t, int64_t>> Reads;
                for (uint32_t Rd = It->second->FirstRead; Rd < It->second->EndRead && Rd < W.Reads.size() && Rd < W.ReadPos.size(); Rd++)
                    if (W.ReadPos[Rd] >= 0) Reads.emplace_back(W.ReadPos[Rd], W.Reads[Rd]);
                std::string Folder, Text;
                if (Treyarch::ReadScriptBundle(Z, Treyarch::BundleLayout::ColdWar, It->second->Pos, Reads, Folder, Text) && !Text.empty())
                    if (Json B = Json::parse(Text, nullptr, false); B.is_object() && B.contains("fields") && B["fields"].is_object())
                        K.Item = std::move(B["fields"]);
            }
            if (K.Item.is_object() && K.Item.contains("name") && K.Item["name"].is_string()) K.Name = K.Item["name"].get<std::string>();
            if (K.Name.empty()) K.Name = std::format("camo_{}", Number);
            // the camo's display name (the item's #b1337846) and its group's (#09801ce6): localized
            // hashes, their texts the index's (Labels)
            for (const auto& [Field, As] : { std::pair<const char*, const char*>{ "#b1337846", "display_name" }, { "#09801ce6", "group_name" } })
            {
                if (!K.Item.is_object() || !K.Item.contains(Field) || !K.Item[Field].is_string()) continue;
                const std::string V = K.Item[Field].get<std::string>();
                if (V.rfind("localized#", 0) != 0) continue;
                const uint64_t H = std::strtoull(V.c_str() + 10, nullptr, 16) & HashMask;
                K.Item[std::string(As) + "_key"] = std::format("localize_{:x}", (unsigned long long)H);
                (std::string(As) == "display_name" ? K.DisplayName : K.GroupName) = H;
            }
            Out.push_back(std::move(K));
        }
        return Out;
    }

    // An entry's records (0x40): the camo material 0, translation 8, scale 0x10, rotation 0x18, normal blend 0x1c,
    // gloss blend 0x20; the base material and the mask's image are the same places of the entry's other two arrays
    const std::map<uint32_t, std::vector<std::vector<ColdWarZone::CamoRecord>>>& ColdWarZone::CamoRecords() const
    {
        const std::lock_guard<std::mutex> G(CamosLock);
        if (RecordsRead) return *RecordsRead;
        auto& Out = RecordsRead.emplace();
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "weaponcamo") || At<int64_t>(Img, I.Pos + 0x10) != -1) continue;
            const uint64_t Count = At<uint64_t>(Img, I.Pos + 8);
            if (Count == 0 || Count > 4096 || I.Pos + 0x20 + (int64_t)Count * 0x20 > std::min(I.End, Size)) continue;
            for (uint64_t E = 0; E < Count; E++)
            {
                const int64_t Entry = I.Pos + 0x20 + (int64_t)E * 0x20;
                const int64_t N = At<uint16_t>(Img, Entry + 0x18);
                const int64_t Bases = Off(PointerAt(Entry)), Masks = Off(PointerAt(Entry + 8)), Records = Off(PointerAt(Entry + 0x10));
                if (N == 0 || Bases < 0 || Records < 0 || Records + N * 0x40 > Size || Bases + N * 8 > Size) continue;
                std::vector<CamoRecord> Set;
                for (int64_t Q = 0; Q < N; Q++)
                {
                    const int64_t At0 = Records + Q * 0x40;
                    CamoRecord R;
                    R.Base = Off(PointerAt(Bases + Q * 8)), R.Material = Off(PointerAt(At0));
                    if (R.Base < 0 || R.Material < 0) continue;
                    if (Masks >= 0 && Masks + N * 8 <= Size) R.Mask = Off(PointerAt(Masks + Q * 8));
                    for (int C = 0; C < 2; C++) R.Translation[C] = At<float>(Img, At0 + 8 + 4 * C), R.Scale[C] = At<float>(Img, At0 + 0x10 + 4 * C);
                    R.Rotation = At<float>(Img, At0 + 0x18), R.NormalBlend = At<float>(Img, At0 + 0x1c), R.GlossBlend = At<float>(Img, At0 + 0x20);
                    Set.push_back(R);
                }
                if (!Set.empty()) Out[(uint32_t)E + 1].push_back(std::move(Set));
            }
        }
        return Out;
    }

    std::string ColdWarZone::LiveMaterialName(uint64_t Hash)
    {
        const auto& Names = GameBlackOpsCW::AssetNameCache.NameDatabase;
        const auto It = Names.find(Hash & HashMask);
        return It != Names.end() ? std::string(FileSystems::GetFileNamePurgeExtensions(It->second)) : std::format("xmaterial_{:x}", Hash & HashMask);
    }

    bool ColdWarZone::ImageOpaque(uint64_t Material, uint32_t Semantic)
    {
        const XMaterial_t M = GameBlackOpsCW::ReadXMaterial(Material);
        const auto I = std::find_if(M.Images.begin(), M.Images.end(), [&](const XImage_t& X) { return X.SemanticHash == Semantic; });
        if (I == M.Images.end() || I->ImagePtr == 0) return false;
        const std::lock_guard<std::mutex> G(CamosLock);
        const auto [It, New] = OpaqueRead.try_emplace(I->ImagePtr, false);
        if (!New) return It->second;
        const auto Dds = GameBlackOpsCW::LoadXImage(XImage_t(ImageUsageType::DiffuseMap, 0, I->ImagePtr, I->ImageName));
        DirectX::ScratchImage Img;
        DirectX::TexMetadata Meta;
        int W = 0, H = 0;
        std::vector<uint8_t> Rgba;
        if (!Dds || FAILED(DirectX::LoadFromDDSMemory(reinterpret_cast<const uint8_t*>(Dds->DataBuffer), Dds->DataSize, DirectX::DDS_FLAGS_NONE, &Meta, Img)) ||
            !ScratchImageToRGBA8(Img, Meta, W, H, Rgba))
            return false;
        for (size_t P = 3; P < Rgba.size(); P += 4)
            if (Rgba[P] < 254) return false;   // (BC7 rounds some of an opaque map's to 254)
        return It->second = !Rgba.empty();
    }

    // What the zone says of its camos, for the install's book: its records, its items' names, and which light
    // map of a moving camo has no transparent pixel (Wear asks it: the image is decoded for that)
    Treyarch::CamoPart ColdWarZone::OwnCamos()
    {
        // (a material header stays one: the part of the zone defining it has its images)
        const bool Alone = std::exchange(Options.ZoneAlone, true);
        Treyarch::CamoPartMaker M;
        M.BaseName = [this](int64_t P) { return LiveMaterialName(At<uint64_t>(Image(), P)); };
        M.ImageName = [this](int64_t P) { return AssetName(Kind::Image, P); };
        M.Material = [this](int64_t P) {
            const uint64_t Address = Live().Addr((uint64_t)P);
            const XMaterial_t Read = GameBlackOpsCW::ReadXMaterial(Address);
            auto Out = Treyarch::PartMaterial(Read);
            Materials::CamoMaterial Look;
            if (ColdWarCamos::DescribeLook(LiveExport::SourceOf(Read), Look) && Look.Moves())
                for (auto& I : Out.Images) I.Opaque = ColdWarCamos::IsLightMap(I.Semantic) && ImageOpaque(Address, I.Semantic);
            return Out;
        };
        for (const auto& [Number, Families] : CamoRecords())
            for (const auto& Records : Families)
            {
                std::vector<Treyarch::CamoPartMaker::Raw> Set;
                for (const CamoRecord& R : Records)
                {
                    auto& To = Set.emplace_back();
                    To.Base = R.Base, To.Mask = R.Mask, To.Material = R.Material;
                    std::copy_n(R.Translation, 2, To.Lay.Translation), std::copy_n(R.Scale, 2, To.Lay.Scale);
                    To.Lay.Rotation = R.Rotation, To.Lay.NormalBlend = R.NormalBlend, To.Lay.GlossBlend = R.GlossBlend;
                }
                M.Add(Number, Set);
            }
        for (const auto& K : ReadCamos()) M.Out.Camos.push_back({ K.Number, K.Name, K.Name != std::format("camo_{}", K.Number) });
        Options.ZoneAlone = Alone;
        return std::move(M.Out);
    }

    Treyarch::CamoPart::Look ColdWarZone::LookOf(const Treyarch::CamoPart::Material& M, uint32_t) const { return ColdWarCamos::Listed(M); }

    std::shared_ptr<const Treyarch::CamoBook> ColdWarZone::Camos()
    {
        return Treyarch::CamoBook::For(*this, Owner, Options, [](uint64_t H, bool Material) {
            const auto& Names = GameBlackOpsCW::AssetNameCache.NameDatabase;
            const auto It = Names.find(H & HashMask);
            return It == Names.end() ? std::string() : Material ? FileSystems::GetFileNamePurgeExtensions(It->second) : It->second;
        });
    }

    std::unique_ptr<ColdWarCamos::Wear> ColdWarZone::Worn(std::shared_ptr<const Treyarch::CamoBook> Book, const Treyarch::CamoPart::Camo& Camo, std::string Display)
    {
        // an image the zone defines is written from it, another one from the zone that does
        if (!ImagesHere)
        {
            auto& Held = ImagesHere.emplace();
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, ImageType()) && HoldsPixels(I.Pos)) Held.emplace(AssetName(Kind::Image, I.Pos), Live().Addr((uint64_t)I.Pos));
        }
        const auto Here = [this](const std::string& Image) {
            const auto It = ImagesHere->find(Image);
            return It != ImagesHere->end() ? It->second : ExportWriters::ImageElsewhere;
        };
        std::vector<std::vector<ColdWarCamos::Channel>> Sets;
        for (auto& Records : Book->Sets(Camo.Number))
        {
            auto& Set = Sets.emplace_back();
            for (auto& R : Records)
            {
                ColdWarCamos::Channel C;
                C.Base = std::move(R.Base), C.Mask = std::move(R.Mask), C.MaterialAddress = R.Material;
                if (!C.Mask.empty()) C.MaskAddress = Here(C.Mask);
                std::copy_n(R.Lay.Translation, 2, C.Translation), std::copy_n(R.Lay.Scale, 2, C.Scale);
                C.Rotation = R.Lay.Rotation, C.NormalBlend = R.Lay.NormalBlend, C.GlossBlend = R.Lay.GlossBlend;
                Set.push_back(std::move(C));
            }
        }
        return std::make_unique<ColdWarCamos::Wear>(Camo.Name, std::move(Display), std::move(Sets), [Book, Here](uint64_t Id) { return Book->Material(Id, Here); },
                                                    [Book](uint64_t Id, uint32_t Semantic) { return Book->Opaque(Id, Semantic); });
    }

    std::shared_ptr<const Materials::ICamo> ColdWarZone::CamoNamed(const std::string& Name)
    {
        const auto Book = Camos();
        const auto Display = Treyarch::CamoDisplay(Owner, Options);
        const Treyarch::CamoPart::Camo* K = Book ? Book->Named(Name, Display) : nullptr;
        return K ? Worn(Book, *K, Display(K->Name)) : nullptr;
    }

    std::vector<DiskGame::IDiskZone::CamoChoice> ColdWarZone::CamosOf(const std::string& Model)
    {
        const auto Book = Camos();
        if (!Book) return {};
        const auto Display = Treyarch::CamoDisplay(Owner, Options);
        return Book->Of(MaterialsOf(Model), *this, "T9", Display);
    }

    // Each camo: camos/<item name>.json and the images of its materials (material 0x158: records
    // 0x30 of 0x18 {image 0, semantic u32 8}, u8 count 0x148) and its swatch; its display name and
    // group name as the install index kept them (Labels)
    void ColdWarZone::ExportCamos(const Context& C, Totals& T)
    {
        using Json = nlohmann::ordered_json;
        auto& Kt = T.Kinds[Kind::Camo];
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();
        std::vector<CamoFacts> Found;
        std::set<std::string> Seen;
        for (const auto& K : ReadCamos())
            if (C.Wants(Kind::Camo, K.Name) && Seen.insert(ExportNaming::Lower(K.Name)).second) Found.push_back(K);
        if (Found.empty()) return;
        const auto Index = Owner != nullptr && !Options.Install.empty() ? DiskGame::ZoneIndex::Kept(*Owner, Options, Options.Install) : nullptr;

        const fs::path Dir = C.KindDir(Kind::Camo);
        std::set<std::string> Images;
        for (size_t N = 0; N < Found.size(); N++)
        {
            auto& K = Found[N];
            if (!C.Advance(N, Found.size(), K.Name)) break;
            Kt.Seen++;
            Json J;
            J["name"] = K.Name;
            J["id"] = K.Number;
            J["zone"] = Name();
            if (K.Bundle != 0) J["item_bundle"] = std::format("{:x}", (unsigned long long)K.Bundle);
            for (const auto& [F, Role] : { std::pair<const char*, const char*>{ "display_name", "name" }, { "group_name", "group" } })
            {
                if (const std::string L = Index ? Index->Label({ Kind::Camo, K.Name }, Role) : std::string(); !L.empty()) J[F] = L;
                const std::string Key = std::string(F) + "_key";
                if (K.Item.is_object() && K.Item.contains(Key))
                {
                    J[Key] = K.Item[Key];
                    K.Item.erase(Key);
                }
            }
            J["weapon_families"] = K.Families.size();
            // each camo material's images, slot by slot
            Json Slots = Json::array(), Mats = Json::array();
            for (const auto& [Material, U] : K.Materials)
            {
                Json M;
                M["material"] = Material;
                M["weapon_families"] = U.Families.size();
                Mats.push_back(std::move(M));
                const uint8_t Count = At<uint8_t>(Img, U.Pos + 0x148);
                const int64_t Records = Off(PointerAt(U.Pos + 0x30));
                for (uint8_t Q = 0; Records >= 0 && Q < Count && Records + (Q + 1) * 0x18 <= Size; Q++)
                {
                    const int64_t Here = Off(PointerAt(Records + Q * 0x18));
                    if (Here < 0 || Here + (int64_t)sizeof(BOCWGfxImage) > Size) continue;
                    const auto G = At<BOCWGfxImage>(Img, Here);
                    Json S;
                    S["material"] = Material;
                    S["slot"] = Q;
                    S["semantic"] = std::format("{:08x}", At<uint32_t>(Img, Records + Q * 0x18 + 8));
                    S["image"] = AssetName(Kind::Image, Here);
                    S["image_id"] = std::format("{:016x}", (unsigned long long)(At<uint64_t>(Img, Here) & HashMask));
                    S["width"] = G.LoadedMipWidth;
                    S["height"] = G.LoadedMipHeight;
                    S["format"] = G.ImageFormat;
                    S["where"] = G.GfxMipMaps != 0 ? "zone" : "named";
                    Images.insert(S["image"].get<std::string>());
                    Slots.push_back(std::move(S));
                }
            }
            J["materials"] = std::move(Mats);
            J["images"] = std::move(Slots);
            if (K.Item.is_object())
            {
                // its menu swatch (image#menu_camo_..._pattern) written too
                if (K.Item.contains("image") && K.Item["image"].is_string() && K.Item["image"].get<std::string>().rfind("image#", 0) == 0)
                {
                    J["icon"] = K.Item["image"].get<std::string>().substr(6);
                    Images.insert(J["icon"].get<std::string>());
                }
                J["item"] = K.Item;
            }
            const std::string Text = J.dump(1, '\t', false, nlohmann::json::error_handler_t::replace) + "\n";
            if (ExportWriters::WriteBytes(Dir / (ExportNaming::SafeFileName(K.Name) + ".json"), reinterpret_cast<const uint8_t*>(Text.data()), Text.size()))
                Kt.Written++;
            else T.Fail(Name(), Kind::Camo, K.Name, "write failed");
        }
        C.Advance(Found.size(), Found.size());
        Counter("camo_images") += Images.size();
        // their images, as a material's: this zone's, the others from the zones that define them
        ExportMaterialImages(std::move(Images), C, T);
    }

    std::string ColdWarZone::EntityString()
    {
        const int64_t List = Root("entitylist");
        if (List < 0) return std::string();
        const auto& Img = Image();
        const uint32_t Count = At<uint32_t>(Img, List + EntityCount);
        Treyarch::EntityCounts N;
        size_t BrushModels = 0;
        std::string Text = Treyarch::EntityText(Img, InlineArray(List, Count, EntitySize), Count, [this](uint64_t A) { return Off(A); },
                                                [this](uint64_t A) { return StringAt(A); }, [this](uint64_t H) { return HashName(H); }, N,
                                                [&BrushModels](uint64_t, int32_t Model) {
                                                    if (Model < 0) return std::string();
                                                    BrushModels++;
                                                    return "*" + std::to_string(Model);
                                                });
        Counter("map_ents") += Count;
        Counter("map_ents_hashes") += N.Hashes;
        Counter("map_ents_hashes_named") += N.HashesNamed;
        Counter("map_ents_brush_models") += BrushModels;
        return Text;
    }

    bool ColdWarZone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
    {
        const int64_t World = Root("gfx_map");
        if (World < 0) return false;
        const auto& Img = Image();
        Scene.Name = StringAt(PointerAt(World + WorldName));
        if (Scene.Name.empty()) Scene.Name = Name();

        // ---- the world: brush model 0 is the level, the others its moving parts
        const uint32_t VertexCount = At<uint32_t>(Img, World + Draw + 0x10);
        const int64_t Positions = Off(PointerAt(World + Draw + 0x18)), Data = Off(PointerAt(World + Draw + 0x38));
        Maps::WorldLayout L;
        L.Image = &Img;
        L.Surfaces = Off(PointerAt(World + WorldSurfaces));
        L.SurfaceCount = (uint32_t)std::max(At<int32_t>(Img, World + WorldSurfaceCount), 0);
        L.Brushes = Off(PointerAt(World + WorldBrushes));
        L.BrushCount = (uint32_t)std::max(At<int32_t>(Img, World + WorldBrushCount), 0);
        L.Indices = Off(PointerAt(World + Draw + 0x60));
        L.IndexCount = At<uint32_t>(Img, World + Draw + 0x58);
        L.SurfaceSize = Treyarch::SurfaceSize, L.FirstVertex = 12, L.TriCount = 38, L.BaseIndex = 40, L.Material = Treyarch::SurfaceMaterial;
        L.BrushSize = 80, L.FirstSurface = 28, L.SurfaceCountAt = 24;
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[map] %s vertices %u at %llx/%llx indices %u at %llx surfaces %u at %llx brushes %u at %llx\n",
                         Scene.Name.c_str(), VertexCount, (long long)Positions, (long long)Data, L.IndexCount, (long long)L.Indices,
                         L.SurfaceCount, (long long)L.Surfaces, L.BrushCount, (long long)L.Brushes);
        const auto MaterialOf = [&](uint64_t Address) {
            return Off(Address) < 0 ? std::string() : Maps::AddMaterial(Scene, GameBlackOpsCW::ReadXMaterial(Address));
        };
        const auto Undrawn = Treyarch::UndrawnSurfaces(L, [&](uint64_t Address) { return Off(Address) < 0 || MaterialDrawn(GameBlackOpsCW::ReadXMaterial(Address)); });
        if (!Undrawn.empty()) Counter("map_surfaces_undrawn") += Undrawn.size();
        L.Skip = &Undrawn;
        L.Sources = true;
        Treyarch::SourceDecals(Img, L, Scene.WorldSurfaces);
        if (const size_t Bad = Maps::AddWorld(Scene, L, Treyarch::WorldVertices(Img, Positions, Data, VertexCount), MaterialOf))
            Counter("map_triangles_unread") += Bad;

        // ---- static models: in the districts' streamed data, by model hash among the zone's models
        std::unordered_map<uint64_t, uint64_t> ModelsByHash;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, ModelType())) ModelsByHash.emplace(At<uint64_t>(Img, I.Pos) & HashMask, Live().Origin() + (uint64_t)I.Pos);
        const Maps::SplineBuffers Splines = Treyarch::SplineBuffers(Img, Off(PointerAt(World + WorldSplines)), Off(PointerAt(World + WorldSplineSegments)),
                                                                    [this](uint64_t A) { return Off(A); }, 100);
        if (const int64_t Districts = Root("districts"); Districts >= 0)
        {
            const uint64_t Count = At<uint64_t>(Img, Districts + DistrictCount);
            const int64_t Array = InlineArray(Districts, Count, DistrictSize);
            for (uint64_t K = 0; Array >= 0 && K < Count; K++)
            {
                const int64_t Key = Off(PointerAt(Array + (int64_t)K * DistrictSize + DistrictStaticModels));
                if (Key < 0) continue;   // a district without static models (Warzone's, zombies' collision districts)
                const int64_t Blob = Off(PointerAt(Key + KeyData));
                if (Blob >= 0)
                {
                    AddDistrictModels(Scene, Models, Img, Blob, At<uint32_t>(Img, Key + KeySize), ModelsByHash, Splines);
                    continue;
                }
                // its data is in the packages, not the zone: the package key at the streamkey's 8
                std::vector<uint8_t> Streamed;
                if (ReadStreamed(At<uint64_t>(Img, Key + KeyPackage), Streamed))
                {
                    Counter("map_districts_streamed_read")++;
                    const size_t Before = Scene.StaticInstances.size() + Scene.SplinedInstances.size();
                    AddDistrictModels(Scene, Models, Streamed, 0, (uint32_t)Streamed.size(), ModelsByHash, Splines);
                    Counter("map_smodels_streamed") += Scene.StaticInstances.size() + Scene.SplinedInstances.size() - Before;
                }
                else
                    Counter("map_districts_not_in_packages")++;
            }
        }

        Counter("map_smodels") += Scene.StaticInstances.size() + Scene.SplinedInstances.size();

        // ---- dynamic models and primary lights
        if (const int64_t Clip = Root("clip_map"); Clip >= 0)
        {
            const uint16_t Count = At<uint16_t>(Img, Clip + ClipDynCount);
            const int64_t List = Off(PointerAt(Clip + ClipDyns));
            for (uint16_t K = 0; List >= 0 && K < Count; K++)
            {
                const int64_t E = List + (int64_t)K * DynSize;
                const int64_t Def = Off(PointerAt(E));
                const uint64_t Model = Def >= 0 ? PointerAt(Def + DynDefModel) : 0;
                const std::string Name = ModelAt(Model);
                if (Name.empty()) continue;
                Maps::Instance In;
                In.Name = "dynmodel_" + std::to_string(K);
                In.Model = Name;
                float Q[4];
                for (int J = 0; J < 4; J++) Q[J] = At<float>(Img, E + 8 + J * 4);
                Maps::AxisFromQuat(Q, In.Axis);
                for (int J = 0; J < 3; J++) In.Origin[J] = At<float>(Img, E + 24 + J * 4);
                Scene.DynamicInstances.push_back(In);
                Models.emplace(Name, Model);
            }
        }
        // ComPrimaryLight (0x2b0): type 64, origin 104, direction 116, colour 200, cosHalfFov 220, fov_feather
        // 224, radius 232 (228 is 0.9 or 1 on mp_sm_central, 232 its spots' 310 to 2560)
        if (const int64_t Com = Root("com_map"); Com >= 0)
            Treyarch::Lights(Img, Off(PointerAt(Com + ComLights)), At<uint32_t>(Img, Com + ComLightCount), { .Size = LightSize, .Color = 200, .Dir = 116, .CosHalfFov = 220, .Radius = 232, .Origin = 104, .Feather = 224,
                               .Unit = Maps::CandelaAtOneInch }, Scene);


        // ---- the entities as the map_ents text, a brush entity naming its brush model ("*N")
        Scene.MapEnts = EntityString();

        // ---- the sun and the baked light (TreyarchProbeLight.h)
        if (const int64_t Lit = Off(PointerAt(World + WorldLighting)) >= 0 ? Off(PointerAt(World + WorldLighting)) : Root("lighting"); Lit >= 0)
        {
            Treyarch::ProbeLight::Source Light{ Img, [this](int64_t Field) { return Off(PointerAt(Field)); },
                                                [](const std::string&, uint64_t Key, uint64_t Bytes, std::string& Why) {
                                                    return Treyarch::ProbeLight::Packaged(CoDAssets::GamePackageCache.get(), Key, Bytes, Why);
                                                } };
            Treyarch::ProbeLight::Sun(Treyarch::ProbeLight::ColdWar, Light, Lit, 0, Scene.Sky);
            if (CoDAssets::GamePackageCache != nullptr) Scene.Lighting = Treyarch::ProbeLight::Read(Treyarch::ProbeLight::ColdWar, std::move(Light), Lit, Scene.MapEnts);
        }
        if (Scene.Sky.SunBrightness <= 0.0f) Scene.Sky.SunBrightness = Treyarch::UsualSun;

        // ---- the sky's model, the fog and the sea, off the first lighting state (its states 0x26a0 each at 0x40,
        // their count at 0x38; four sky entries from 0x24e0); then the decals the level projects
        if (const int64_t Lit = Root("lighting"); Lit >= 0 && At<uint32_t>(Img, Lit + 0x38) > 0)
            if (const int64_t State = Off(PointerAt(Lit + 0x40)); State >= 0)
            {
                int Found = -1;
                for (int K = 0; K < 4 && Found < 0; K++)
                {
                    const uint64_t Address = PointerAt(State + 0x24e0 + K * 0x28);
                    const std::string Sky = ModelAt(Address);
                    if (Sky.empty() || Sky == "skybox_default_black") continue;
                    Scene.Sky.Model = Sky;
                    Models.emplace(Sky, Address);
                    Found = K;
                }
                Treyarch::AirOf(Img, State, { .SunYaw = 0x50, .Skies = 0x24e0, .Fog = 0x7dc, .Sea = 0x778 }, Found, Scene);
            }
        Treyarch::Decals(Img, World, { .Count = 0x578, .List = 0x580, .Size = 0xd8, .Axis = 0xc, .Half = 0x6c, .Feather = 0x78, .Reveal = 0x84, .Uv = 0x94, .Placed = false,
                                       .Facing = 0xd0, .Material = 0xb8, .Paint = 0x590, .PaintPixels = 0x28, .PaintWidth = 0xa0 },
                         [this](int64_t P) { return PointerAt(P); }, [this](uint64_t A) { return Off(A); },
                         [&](uint64_t Address) { return Off(Address) < 0 ? std::string() : Treyarch::DecalMaterial(Scene, GameBlackOpsCW::ReadXMaterial(Address)); }, Scene);

        if (const size_t Left = Treyarch::PlaceBrushModels(Scene)) Counter("map_brushmodels_unplaced") += Left;
        AddVehicleModels(Scene, Models);   // a vehicle kept as a script_model of its model

        // ---- the collision (ClipMap.h): the world's brushes and triangles, the brush models'
        if (const int64_t Clip = Root("clip_map"); Clip >= 0)
        {
            Maps::ClipSource Src;
            Src.Image = &Img;
            Src.Off = [this](uint64_t Address) { return Off(Address); };
            Src.String = [this](uint64_t Address) { return StringAt(Address); };
            std::map<std::string, size_t> Unread;
            ColdWar::ReadClipMap(Scene.Collision, Src, Clip, Unread);
            for (const auto& [Key, Value] : Unread) Counter("map_" + Key) += Value;
        }

        // ---- the terrain (Terrain.h): each surface's heightmap grid, drawn and as collision triangles
        // (after the clip map, which starts the collision afresh)
        if (const int64_t Terrain = Root("terraingfx"); Terrain >= 0)
        {
            ColdWar::TerrainSource Src;
            Src.Image = &Img;
            Src.Off = [this](uint64_t Address) { return Off(Address); };
            Src.Pixels = [this](int64_t Pos, std::vector<uint8_t>& Out, uint32_t& W, uint32_t& H) { return ImagePixels(Pos, Out, W, H); };
            Src.ImageName = [this](int64_t Pos) { return AssetName(Kind::Image, Pos); };
            Src.Inline = [this](int64_t Pos, int64_t Size) { return InlineReads(Pos, Size); };
            Src.Material = [&](uint64_t Address) { return Off(Address) < 0 ? std::string() : Maps::AddMaterial(Scene, GameBlackOpsCW::ReadXMaterial(Address)); };
            std::map<std::string, size_t> Read;
            ColdWar::ReadTerrain(Scene, Src, Terrain, ColdWar::TerrainOptions(), Read);
            for (const auto& [Key, Value] : Read) Counter("map_" + Key) += Value;
        }
        return true;
    }

    class ColdWarGame final : public DiskGame::IDiskGame
    {
    public:
        // an asset named since the install index was built (hash-slinging-slasher's, cod-name-db's):
        // the index keeps it under the <prefix>_<60-bit hash> its readers gave it then
        std::vector<std::string> IndexAliases(DiskGame::Kind K, const std::string& Name) const override
        {
            return Treyarch::HashedAliases(K, Name);
        }
        const char* Id() const override { return "coldwar"; }
        const char* Title() const override { return "Call of Duty: Black Ops Cold War"; }
        const char* Engine() const override { return "T9"; }
        std::vector<std::string> Aliases() const override { return { "coldwar-disk-export" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<ColdWarZone>(std::string()); }
        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads, DiskGame::MapLighting, DiskGame::MapLightingState };
            return Own;
        }
        // the language's core_common strings, decrypted, their keys hashed as BO4's
        // (Treyarch::HashedLocalizeKey): multiplayer maps by mpui/ (mp_black_sea "Armada"),
        // Fireteam maps by mpui/ or presence/ (wz_duga "Duga"), a ww_ copy of a level by its own;
        // the zombies maps' zmui/ keys have no text in this build, the campaign's keys are not known
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming = [] {
                LevelNaming N;
                N.From = { "??_core_common" };
                N.Keys = { { "mp_*", { "MPUI/{REST}", "MPUI/{NAME}", "PRESENCE/{NAME}" } },
                           { "wz_*", { "MPUI/{NAME}", "PRESENCE/{NAME}" } },
                           { "zm_*", { "ZMUI/{REST}", "PRESENCE/{NAME}" } },
                           { "*_mp_*", { "MPUI/{REST2}", "MPUI/MP_{REST2}", "PRESENCE/MP_{REST2}" } },
                           { "*_wz_*", { "MPUI/WZ_{REST2}", "PRESENCE/WZ_{REST2}" } } };
                N.Hashed = Treyarch::HashedLocalizeKey;
                return N;
            }();
            return &Naming;
        }

        // a .ff, a folder of them, or casc:<pattern> pulled from the install (--install) with the .fd patches
        bool Zones(const std::string& Input, const ExportOptions& Options, std::vector<std::string>& Out,
                   std::string& Error) const override
        {
            if (Input.rfind("casc:", 0) != 0) return IDiskGame::Zones(Input, Options, Out, Error);
            const auto P = Packages(Options, Error);
            if (P != nullptr) Out = TreyarchPackages::ExtractFastFiles(P.get(), Input.substr(5), FastFileDir(Options), Error);
            if (P != nullptr && Out.empty()) Error = "no fast file matches " + Input + " " + Error;
            return !Out.empty();
        }

        // the fast files in CASC
        bool ListZones(const std::string& Install, const ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override
        {
            const auto P = TreyarchPackages::Open<XSUBCache>(Install);
            if (P != nullptr) Names = TreyarchPackages::ListFastFiles(P.get());
            if (Names.empty()) Error = "no fast file in " + Install;
            return !Names.empty();
        }

        // its zones open on the index's workers: before its session a zone only decompresses its
        // fast file (from the cache ResolveZones, serialized, pulled it into) and is walked; its
        // fixups, weights and its sounds' dry run (under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        // the zones holding weaponcamo (core_common 121 camos, core_frontend, zm_common and the zombies
        // maps' zm_<map>), which an index of before them reads again
        bool IndexRereads(Kind K, const std::string& Zone) const override
        {
            if (K != Kind::Camo) return true;
            const std::string S = ExportNaming::Lower(std::filesystem::path(Zone).stem().string());
            return S == "core_common" || S == "core_frontend" || (S.rfind("zm_", 0) == 0 && S.find('_', 3) == std::string::npos);
        }
        // the camos' book (Treyarch::CamoBook), its parts not kept yet read behind the GUI
        bool CamosKept(const DiskGame::ExportOptions& Options) const override { return Treyarch::CamoBook::Missing(*this, Options).empty(); }
        void KeepCamos(const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel) const override
        {
            Treyarch::CamoBook::KeepAll(*this, Options, Step, Cancel);
        }
        bool IndexWeighsSounds() const override { return true; }
        bool MayWearCamo(const std::string& Model) const override
        {
            const std::string M = ExportNaming::Lower(Model);
            return M.rfind("wpn_t9_", 0) == 0 || M.rfind("attach_t9_", 0) == 0;
        }

        // each picked fast file pulled from CASC (with its .fd patch) into the cache
        bool ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const ExportOptions& Options,
                          std::vector<std::string>& Out, std::string& Error) const override
        {
            return TreyarchPackages::ExtractZones(TreyarchPackages::Open<XSUBCache>(Install).get(), Install, Names, FastFileDir(Options), Out, Error);
        }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const override
        {
            // the packages the live readers stream mesh, image and sound data from (--install)
            auto Packages = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XSUBCache>(Options.Install);
            if (!Options.Install.empty() && Packages == nullptr)
            {
                Error = "could not open the packages of " + Options.Install;
                return nullptr;
            }
            auto Zone = std::make_unique<ColdWarZone>(Path);
            Zone->ServesPackages(std::move(Packages));
            Zone->Owner = this, Zone->Options = Options;   // (the index its camos' labels are read from)
            if (!Zone->Open(Error)) return nullptr;
            if (Options.Indexing) Treyarch::CamoBook::Keep(*Zone, fs::path(Path).filename().string(), *this, Options);
            return Zone;
        }

        // the string cipher's strings (DiskGame::EnsureStringCipher): every zone's string table
        // (ColdWarZone::ZoneStrings' layout); its b1 is no hash of the text: known names check a fit
        const DiskGame::CipherSource* CipherStrings() const override
        {
            static const DiskGame::CipherSource Source = [] {
                DiskGame::CipherSource S;
                S.Profile = "t9";
                S.Exe = "BlackOpsColdWar.exe";
                S.HashChecked = false;
                S.Strings = [](const std::string&, ByteView Z, bool, std::vector<std::string>& Script, std::vector<std::string>&) {
                    if (Z.size() < 0x28) return;
                    const int32_t Count = ExportNaming::At<int32_t>(Z, 0);
                    if (ExportNaming::At<uint64_t>(Z, 8) == 0 || Count <= 0 || 0x28 + (size_t)Count * 8 > Z.size()) return;
                    size_t Text = 0x28 + (size_t)Count * 8;
                    for (int32_t K = 0; K < Count && Text < Z.size(); K++)
                    {
                        if (ExportNaming::At<uint64_t>(Z, 0x28 + (int64_t)K * 8) != ~0ull) continue;
                        const auto End = std::find(Z.begin() + (std::ptrdiff_t)Text, Z.end(), 0);
                        Script.emplace_back(Z.begin() + (std::ptrdiff_t)Text, End);
                        Text = (size_t)(End - Z.begin()) + 1;
                    }
                };
                return S;
            }();
            return &Source;
        }

        // the AI types, characters, anim maps and weapons of the zone, then of the zones loaded with
        // it (zm_common holds the zombies' AI types; core_common the weapons)
        std::vector<std::string> AnimOwnerDocuments() const override { return { TreyarchAnimOwners::DocumentName }; }
        void AnimOwners(const ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            static const TreyarchAnimOwners::Family Shared = { { "zm_*", { "zm_common", "core_common" } },
                                                               { "mp_*", { "mp_common", "core_common" } },
                                                               { "wz_*", { "wz_common", "core_common" } },
                                                               { "cp_*", { "cp_common", "core_common" } },
                                                               { "core_*", { "core_common" } } };
            TreyarchAnimOwners::Fill(*this, Options, Shared, Zones, Out);
        }

    private:
        static std::shared_ptr<CoDPackageCache> Packages(const ExportOptions& Options, std::string& Error)
        {
            auto P = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XSUBCache>(Options.Install);
            if (P == nullptr) Error = "casc: zones need --install";
            return P;
        }
    };

    const ColdWarGame Game;
    const DiskGame::Registration Registered(Game);
}
