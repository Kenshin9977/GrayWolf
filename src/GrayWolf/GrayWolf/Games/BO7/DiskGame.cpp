#include "stdafx.h"

// Black Ops 7 on the disk template: a ZonekitZone with the bo7 profile (zone format iwctx), served to
// Black Ops 7's own readers (GameBlackOps7.cpp). The install is plain Steam files (Call of Duty HQ,
// cod25): each .ff with its .fp update patch beside it (Games/IW/Container25.cpp applies it), the
// streamed meshes, images and sounds in its .xsub packages (XSUBCache, version 23).
// What is Black Ops 7's own: pointers DB_RewindPrepare decides (linked by the walker, ZoneTableWalker
// PointerIf), assets named by a 63-bit hash, the LOD surfaces the game copies at load.

#include "CoDAssets.h"
#include "DiskGame.h"
#include "Games/BO7/BO7Family.h"
#include "Games/BO7/LevelLook.h"
#include "Games/BO7/Perks.h"
#include "Games/BO7/TechsetFormat.h"
#include "Games/BO7/VfxLayout.h"
#include "Games/IW/IwWeaponStats.h"
#include "ExportWriters.h"
#include "FastFile.h"
#include "FileSystems.h"
#include "GameBlackOps7.h"
#include "HalfFloats.h"
#include "MapLive.h"
#include "PackedZones.h"
#include "Games/Common/MeshDecode.h"
#include "Games/Common/HavokTagfile.h"
#include "Games/Common/StringCipher.h"
#include "Games/IW/IWZone.h"
#include "Games/IW/IwBesideZones.h"
#include "Games/IW/IwCamoBook.h"
#include "Games/IW/IwCamoItems.h"
#include "Games/IW/IwctxAnimOwners.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwLanguageNames.h"
#include "Games/IW/IwPieces.h"
#include "Games/IW/IwSky.h"
#include "Games/IW/IwTerrain.h"
#include "Games/IW/IwVision.h"
#include "Games/Treyarch/TreyarchPackages.h"
#include "SettingsManager.h"
#include "Strings.h"
#include "WraithNameIndex.h"
#include "XSUBCache.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;

namespace
{
    // XModel (0xd8): its name at 8, the LODs' pointer 0x90 (u8 0x12 records of 0x48: the
    // xmodelsurfs at 0, the surfaces the game copies from it at 8); XModelSurfs keeps them at 8
    constexpr int64_t ModelName = 8, ModelLodCount = 0x12, ModelLods = 0x90, LodSize = 0x48, LodSurfs = 8, ModelSurfsSurfs = 8;

    // Anim owners (Games/IW/IwctxAnimOwners.h): xanimset (its states and aliases name the xanims);
    // character {body, head, archetype script strings} (their hashes' low u32) at the Spec's
    // CharacterStrings (Black Ops 7's 0xe8: 0x68, 0x70, 0x88); one layout per such triple, kept
    const IwctxAnimOwners::Layout& AnimOwnerLayout(const BO7Family::Spec& S)
    {
        static std::mutex Lock;
        static std::map<std::array<int64_t, 3>, IwctxAnimOwners::Layout> Made;
        const std::lock_guard<std::mutex> Hold(Lock);
        auto Found = Made.find(S.CharacterStrings);
        if (Found != Made.end()) return Found->second;
        IwctxAnimOwners::Layout L;
        L.Sets = { "xanimset" };
        L.Nodes = { "xanimsetstate", "xanimsetalias" };
        L.CharBody = S.CharacterStrings[0], L.CharHead = S.CharacterStrings[1], L.CharArchetype = S.CharacterStrings[2];
        L.AnimName = [](uint64_t H) { return GameBlackOps7::HashName("xanim", H); };
        L.AssetName = [](const char* T, uint64_t H) { return GameBlackOps7::HashName(T, H); };
        return Made.emplace(S.CharacterStrings, std::move(L)).first->second;
    }

    class BO7Zone final : public IWZone
    {
    public:
        BO7Zone(const std::string& Path, const BO7Family::Spec& S) : IWZone(Path), Family(S)
        {
            using namespace DiskGame;
            Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
            Exports(Kind::Map, [this](const Context& C, Totals& T) { ExportMap(C, T); });
            Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
            // gscobj (0x18, 0x3861c50): {XHash name, u32 len 8, buffer 0x10}, a GSCOBJ acts reads
            Exports(Kind::Script, [this](const Context& C, Totals& T) {
                ExportScripts(C, T, Scripts::Acts, { { "gscobj", [this](int64_t Pos, Scripts::Script& S) {
                                  S.Compiled = true;
                                  return BytesAt(PointerAt(Pos + 0x10), At<uint32_t>(Image(), Pos + 8), S.Bytes);
                              } } });
            });
            // rawfiles, luafile (0x60) {hash, i32 size 0x3c, buffer 0x40} and string tables, their
            // strings encrypted as the localized ones
            ExportsHashedRawfiles(0x3c, 0x40);
            {
                const auto& M = Family.Material;
                ExportsMaterialLinks({ M.SlotCount, M.ImageCount, M.Slots, M.Images, M.Techset, M.Flags, M.Layers, M.Constants, M.ConstantCount, 0x88 });
            }
            // soundbank (0x40): aliases 0x20 (u32 count 0x34) of 0x48 {entries 0x10, hash 0x18, u16
            // count 0x34}, an entry 0x30 with its sndasset at 0x20
            {
                const auto& L = Family.SoundLinks;
                ExportsSoundLinks({ L[0], L[1], L[2], L[3], L[4], L[5], L[6], L[7] });
            }
            if (Family.Techsets != nullptr) ExportsTechsets(Family.Techsets());
            // a model's LODs another zone holds (the hands' base) loaded beside first; its materials
            // another zone defines (a weapon part's base materials): their images as the zones the
            // install index names have them
            if (const auto* Models = ExporterOf(Kind::Model))
                Exports(Kind::Model, [this, Read = *Models](const Context& C, Totals& T) {
                    LoadMeshesBeside(C);
                    BookMaterialsElsewhere();
                    const CoDAssets::Scoped Images(GameBlackOps7::ImagesElsewhere, [this](const std::string& Hash, IWMaterialBooks::ImageList& Out) {
                        return HashedImagesElsewhere(Hash, Out, [](uint64_t H) { return GameBlackOps7::HashName("ximage", H); });
                    });
                    const CoDAssets::Scoped Details(GameBlackOps7::DetailsElsewhere, [this](const std::string& Hash, std::string& Techset, int& SortKey) {
                        IWMaterialBooks::Extra E;
                        if (MaterialsElsewhere == nullptr || !MaterialsElsewhere->Details(Hash, E)) return false;
                        if (!E.Techset.empty()) Techset = GameBlackOps7::HashName("xtechset", std::stoull(E.Techset, nullptr, 16));
                        SortKey = E.SortKey;
                        return true;
                    });
                    Read(C, T);
                });
            // material (Family.Material) with its atlas, and particlesystem (0x80) as the vfx core's JSON (Games/IW/Vfx.h)
            ExportsMaterials("material", Treyarch::MaterialKind(Materials(), [this](uint64_t A, nlohmann::ordered_json& J) {
                Vfx::AddAtlas(J, Family.VfxLayout(), Image(), Off(A), Family.Material.Size);
            }));
            ExportsFx("particlesystem", [this](const Context& C, Totals& T) {
                auto Z = EffectView();
                Z.AssetName = [this](int64_t Pos) { return AssetName(Kind::Fx, Pos); };
                Z.ReadMaterials(C, Materials());
                Vfx::Counts N;
                ExportEffects(C, T, "particlesystem", [&](int64_t Pos, const std::string& Name, std::string& J) {
                    // an asset another zone defines: its name hash (bit 63), or its hash at 0 in a zone served beside
                    return Vfx::ReadSystem(Z, Family.VfxLayout(), Pos, Name, J, &N, [this](uint64_t A) {
                        if (A >> 63)
                        {
                            if (std::string K = KnownHash(A & 0x7FFFFFFFFFFFFFFFull); !K.empty()) return K;
                            return GameBlackOps7::HashName("xasset", A);
                        }
                        return Locate(A, 8) != nullptr ? GameBlackOps7::HashName("xasset", Get<uint64_t>(A)) : std::string();
                    });
                });
                for (const auto& [K, V] : N.Named()) Counter(K) += V;
            });
            const auto Decrypted = [this](const std::string& Raw) { return IWZone::Decrypted(Raw); };
            // a bundle value's type codes as the game's own value loader reads them (BundleTypes)
            ScriptBundleLayout Bundles;
            for (const auto& [Code, Value] : Family.BundleTypes)
            {
                if (Bundles.Types.size() <= Code) Bundles.Types.resize((size_t)Code + 1, BundleValue::Raw);
                Bundles.Types[Code] = Value;
            }
            // scriptbundle (0x30, its loader 0x3887630, a table's 0x3887a40, a value's 0x3888060)
            ExportsScriptBundles(Bundles, Decrypted);
            // mapinfo (0xe8, its loader 0x386cd80): what getactivemapinfobundle() returns, a
            // scriptbundle's table at 0xc8 (the table loader 0x3887a40: destructibles, their loot...);
            // string fields 8 to 0x30, 0x40, 0x48 (8 the map, 0x10 its game types, 0x18 its scripts'
            // folder, 0x30 its loading image's name, 0x40 its omnvars table: their values on the 104
            // mapinfos of code_post_gfx and global), an image at 0x38. Named by HashIWAsset (no type
            // prefix): 0x8 is the name on 84 of them
            ExportsBundleTrees(Kind::MapInfo,
                               { { "mapinfo", 0xc8, -1,
                                   { { "map", 0x08 }, { "gametypes", 0x10 }, { "script_folder", 0x18 }, { "0x20", 0x20 }, { "0x28", 0x28 },
                                     { "loading_image_name", 0x30 }, { "omnvars_table", 0x40 }, { "0x48", 0x48 } },
                                   { { "loading_image", 0x38 } },
                                   [](const std::string& Name) { return GameBlackOps7::HashIWAsset(Name); } } },
                               Bundles, Decrypted);
            // aitype (0x178): a scriptbundle's table at 0xb0 (the table loader 0x3887a40), a string at
            // 0x78. Named by HashIWAsset("aitype:<name>")
            ExportsBundleTrees(Kind::AiTypes,
                               { { "aitype", 0xb0, -1, { { "0x78", 0x78 } }, {},
                                   [](const std::string& Name) { return GameBlackOps7::HashIWAsset("aitype:" + Name); } } },
                               Bundles, Decrypted);
            ExportsPerks(Bundles, Decrypted);
            // scriptable (0xd8, its loader 0x3888d90) and scriptablevariant (0x58, 0x388f490): no
            // key/value table, dumped by offset
            ExportsStructDumps(Kind::Scriptables, DumpTypes(Family.Scriptables), Decrypted);
            // the zone's entities, one TSV (IwctxReaders::ExportMapEnts): the entity strings, the spawn
            // points and the scriptable instances (MapEntities)
            Exports(Kind::MapEnts, [this](const Context& C, Totals& T) {
                std::vector<IwctxReaders::MapEntity> Ents;
                EntityStrings(Ents);
                MapEntities(Ents);
                IwctxReaders::ExportMapEnts(C, T, Name(), Ents);
            });
            ExportsAssetRefs(Decrypted);
            ExportsCamos(Camos());
            ExportsMovies(Family.Movies);
            ExportsColumnTables(ColumnTypes::Bo6, Decrypted);
            // the weapon assets as struct dumps, a weapon's name at 8, an attachment's at 0x248, its
            // tunables, accuracy, blueprints named after it; the fields proven so far named (WeaponFields)
            ExportsStructDumps(Kind::Weapons, DumpTypes(Family.Weapons), Decrypted);
            // the weapon stats table: this zone's facts, then the table rebuilt from every zone's (Games/IW/IwWeaponStats.h)
            if (Family.Stats != nullptr)
                Exports(Kind::WeaponStats, [this, Decrypted](const Context& C, Totals& T) {
                    LearnIndexedModels();
                    IwWeaponStats::ZoneView V;
                    V.Image = &Image();
                    V.Walk = &Walk();
                    V.Off = [this](uint64_t A) { return Off(A); };
                    V.Text = [this, Decrypted](int64_t Field) {
                        const std::string S = TextAt(Field);
                        return S.empty() ? S : Decrypted(S);
                    };
                    V.LocalizeText = [this](int64_t Pos) {
                        std::string Key, Text;
                        LocalizeEntry(Pos, Key, Text);
                        return Text;
                    };
                    // an attachment's perks: the low u32 of their script string hashes
                    V.ScriptString = [](uint32_t H) { return IwctxReaders::ScriptString32(H); };
                    IwWeaponStats::Export(*Family.Stats(), V, fs::path(FastFilePath()).stem().string(), C, T);
                });
        }

        const BO7Family::Spec& Family;   // what the game on this engine moved
        // ---- the perks kind (below, with the zone's other data kinds)
        void ExportsPerks(const ScriptBundleLayout& Bundles, const std::function<std::string(const std::string&)>& Decrypted);
        // ---- the camo kind (below, after the perks)
        ZonekitZone::CamoLayout Camos();
        std::shared_ptr<const Materials::ICamo> CamoNamed(const std::string& Name) override
        {
            return IwCamoBook::Camos(*this, Owner, Options, Install, Family.CamoSlots).Named(Name);
        }
        std::vector<CamoChoice> CamosOf(const std::string& Model) override
        {
            return IwCamoBook::Camos(*this, Owner, Options, Install, Family.CamoSlots).Of(Model, MaterialsOf(Model));
        }
        // the zone's camo items by camo hash: the script bundles whose "ref" names a camo of the zone
        // (IwCamoItems), found once by that field alone
        const std::map<uint64_t, IwCamoItems::Item>& CamoItems() const;
        mutable std::optional<std::map<uint64_t, IwCamoItems::Item>> CamoItemsRead;
        mutable std::mutex CamoItemsLock;
        static std::vector<DumpType> DumpTypes(const std::vector<BO7Family::DumpType>& Types)
        {
            std::vector<DumpType> Out;
            for (const auto& T : Types) Out.push_back({ T.Type, T.NameAt, T.Fields, T.IdAt });
            return Out;
        }

        // ---- the default parts' model names: a part's models are named by hash, most of them in the
        // transient zones (mp_av_* view, mp_aw_* world) the hash packages do not name; the install index
        // lists each model by the name it is exported under, so its hash names it. The index kept for the
        // install is read once (whatever tables built it: the names do not depend on them); none, no names.
        static std::unordered_map<uint64_t, std::string>& IndexedModels()
        {
            static std::unordered_map<uint64_t, std::string> Models;
            return Models;
        }
        void LearnIndexedModels() const
        {
            static std::once_flag Once;
            std::call_once(Once, [this] {
                if (Owner == nullptr || Install.empty()) return;
                const auto Index = DiskGame::ZoneIndex::Kept(*Owner, Options, Install);
                if (!Index) return;
                auto& Models = IndexedModels();
                for (size_t Z = 0; Z < Index->Zones().size(); Z++)
                    for (const auto& A : Index->Defined(Z))
                        if (A.K == DiskGame::Kind::Model) Models.emplace(GameBlackOps7::HashIWAsset(A.Name), A.Name);
            });
        }
        static std::string PartModelName(uint64_t Hash)
        {
            if (const auto It = IndexedModels().find(Hash & 0x7FFFFFFFFFFFFFFFull); It != IndexedModels().end()) return It->second;
            return GameBlackOps7::HashName("xmodel", Hash);
        }
        // ---- the weapon stats' layout (IwWeaponStats.h): every offset proven from the exe (RVAs of
        // bo7_flat.exe, PE timestamp 0x6aadce0e; graywolf-tools fields.md)
        static const IwWeaponStats::Layout& StatsLayout();

        // each sndasset, named by its hash (an index name in another of the game's languages when
        // the index lacks it: IwLanguageNames), decoded by GameBlackOps7::ReadXSound (Games/IW/IwctxReaders'
        // export, shared with Black Ops 6)
        void ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T)
        {
            std::vector<IwctxReaders::SoundEntry> Found;
            if (const size_t N = FindSounds(Found, OpenedPartially() ? C.Only.get() : nullptr)) Counter("sounds_named_by_language") += N;
            for (auto& E : Found) E.Address = Live().Addr((uint64_t)E.Pos);
            IwctxReaders::ExportSounds(C, T, Name(), Found);
        }

        bool SoundHeaders(std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out, std::vector<int64_t>* At) const override
        {
            std::vector<IwctxReaders::SoundEntry> Found;
            FindSounds(Found);
            IwctxReaders::TellSounds(Image(), Found, Out, At);
            return true;
        }

        // the zone's sndassets, named; how many another language's name named
        // (Only: the sounds a zone read for them alone is asked)
        size_t FindSounds(std::vector<IwctxReaders::SoundEntry>& Found, const DiskGame::Selection* Only = nullptr) const
        {
            static IwLanguageNames ByLanguage({ std::begin(GameBlackOps7::Languages), std::end(GameBlackOps7::Languages) });
            std::vector<uint64_t> Hashes;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "sndasset"))
                {
                    Hashes.push_back(At<uint64_t>(Image(), I.Pos));
                    Found.push_back({ GameBlackOps7::HashName("xsound", Hashes.back()), 0,
                                      At<uint16_t>(Image(), I.Pos + GameBlackOps7::SoundRate), At<uint32_t>(Image(), I.Pos + GameBlackOps7::SoundFrames), I.Pos,
                                      At<uint8_t>(Image(), I.Pos + IwctxReaders::SoundChannels) });
                }
            return ByLanguage.Rename(Hashes, Found, Only);
        }

        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;
        // the zone's entity strings (the map's and its script brush models'), then the entities
        // map_ents keeps as records (spawn points, scriptable instances)
        void EntityStrings(std::vector<IwctxReaders::MapEntity>& Out) const;
        void MapEntities(std::vector<IwctxReaders::MapEntity>& Out) const;
        // the spawn points (map_ents' list, or each map_spawn_points asset's), this zone's, and with
        // AlsoBeside those of the zones served beside it (MW4: the map's _subset_ai zone)
        void SpawnPoints(std::vector<IwctxReaders::MapEntity>& Out, bool AlsoBeside) const;

        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }

        // its characters' bodies and heads, of the zone and those served beside it (IwctxAnimOwners::BodyHeads)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override;

        // the models its scriptable attaches (Games/IW/IwPieces.h)
        std::vector<WornPiece> WornPieces(int64_t Pos) override
        {
            std::vector<WornPiece> Out;
            for (const auto& P : IwPieces::Of(IwPieces::BlackOps7, [this](uint64_t A, uint64_t N) { return Locate(A, N); }, Live().Addr((uint64_t)Pos)))
                Out.push_back({ Mapped(P.Model) ? AssetName(DiskGame::Kind::Model, (int64_t)(P.Model - Live().Origin())) : GameBlackOps7::HashName("xmodel", P.Model), P.Tag });
            return Out;
        }

        // its string tables, and the anim owners' facts of the zone and of the zones served beside
        // it (a level's global zones: "beside" then set), its scene bundles, AI types and entities
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            Out.emplace_back(IwctxAnimOwners::DocumentName, AnimOwnerFacts());
        }
        std::string AnimOwnerFacts() const;

        // ---- the weapon fields named in the weapons kind's dumps. Each is proven by the game's code
        // (the GSC builtin reading it, from its table at 0xcbf78a0 of the decrypted exe, names by their
        // script hash; addresses are RVAs of that exe, PE timestamp 0x6aadce0e) or by published stats
        // (codmunity.gg, base weapons, 2026-10-17) the dump equals on the weapons listed. Ranges in
        // inches (39.37 a metre), times in ms. Candidates not proven stay unnamed.
        static std::map<std::string, DumpField> WeaponFields()
        {
            std::map<std::string, DumpField> F = {
                // its name as GSC names it: equal to the asset's on all 241 weapons of global_stream_mp
                { "0x0008", { "name", "" } },
                // the weapon definition: weaponclipsize/weaponfiretime reach the tunables through
                // weapon->0x20->0x1b30 (0x4637cf8, 0x463ac27)
                { "0x0020", { "weapon_def", "" } },
                { "0x0020/0x1b30", { "tunables", "" } },
                // the localize key of its display name: sat_weapon/<name>, AK-27 for sat_ar_kite (ens_global)
                { "0x0040", { "display_name", "" } },
                // bullet penetration: the depth scale (0x46489e0) and, in the definition, the level u8
                // (0x4648ad0: 0 none, shotguns 1, SMGs 2, rifles 3, LMGs and snipers 4)
                { "0x0488", { "penetration_depth_scale", "f32" } },
                { "0x0020/0x1a40", { "penetration_level_u8@0", "" } },
            };
            // slot s's default attachment, +0x3a0 + 8 s (0x4697c87, when the weapon blueprint gives none)
            for (int S = 1; S < StatsLayout().SlotCount; S++)
                F[std::format("0x{:04x}", StatsLayout().DefaultAttachments + 8 * S)] = { std::format("default_attachment_slot{}", S), "" };
            return F;
        }
        static std::map<std::string, DumpField> TunablesFields()
        {
            std::map<std::string, DumpField> F = {
                // ms between shots: weaponfiretime (0x463aca4, read with 0x5ce8, returned * 0.001)
                { "0x5cd4", { "fire_time", "i32" } },
                // weaponburstcount (0x4654000)
                { "0x5d1c", { "burst_count", "i32" } },
                // weaponstartammo (0x46795ca): 0x5d38 when not 0, else 0x5d34; weaponmaxammo (0x4669196)
                // takes 0x5d3c when not 0
                { "0x5d34", { "start_ammo", "i32" } },
                { "0x5d38", { "start_ammo_override", "i32" } },
                { "0x5d3c", { "max_ammo_override", "i32" } },
                // weaponclipsize (0x4637d06), scaled by the attachments' clip_size_scale
                { "0x5d48", { "clip_size", "i32" } },
                // Equal to every value the patch notes give (codmunity.gg, 2026-10-17), the mode's
                // tunables: m/s, M15 Mod 0 BR/RES 920, M10 Breacher BR/RES 450, M8A1 900, Sokol 545 BR/RES 890
                { "0x0030", { "muzzle_velocity", "f32" } },
                // ms, first of 4 times 0x462ee30 reads together (0 or less: a default); equal to every
                // aim-down-sight time the patch notes give: Akita BR/RES 210, M8A1 265, M10 Breacher 250,
                // Sturmwolf 45 160
                { "0x5dac", { "ads_time", "i32" } },
                // 0x461f8d0: sprint out time = max(1, (int)(animpkg time * this * the attachments' and perks'
                // scales)): M8A1 220 * 0.91 = 200, M10 Breacher 210 * 0.74 = 155 (patch notes)
                { "0x5a9c", { "sprint_out_time_scale", "f32" } },
                // 0x43a28f0 speed slot 2 (the speed times 0x43cde50's sprint multiplier, times the suit's
                // super sprint multiplier when super sprinting) goes through 0x439f4e0's scale built
                // from 0x5c14, or 0x5c28 when super sprinting
                { "0x5c14", { "sprint_speed_scale", "f32" } },
                { "0x5c28", { "super_sprint_speed_scale", "f32" } },
                // 0x439f4e0 entry e6c: every speed function (0x439ee80, 0x439f0a0, 0x43a05e0, 0x43a0fb0)
                // hands it to 0x439f3f0 as the stance-1 speed, and stance 1 is ps+0x1c bit 0, the bit
                // the getstance builtin (0x74f4e20) answers "prone" for
                { "0x5c08", { "prone_speed_scale", "f32" } },
                // u8 0x5dfc the fire type (weaponisauto, weaponissemiauto, weaponisbeam: 0x46559c0), u8
                // 0x5dfd bolt action (weaponisboltaction: 0x4662f50)
                { "0x5dfc", { "fire_type_u8.bolt_action_u8", "" } },
                // the wait after a burst (0x4637000), the standing move scales (base, aiming: 0x43a05e0),
                // the magazines of reserve of a by-magazine weapon (0x46690c0)
                { "0x5a50", { "burst_delay", "f32" } },
                { "0x5bf0", { "move_speed_scale", "f32" } },
                { "0x5bfc", { "ads_move_speed_scale", "f32" } },
                { "0x5d60", { "reserve_clips", "i32" } },
                // the explosion (0x4639d80): centre / edge damages, three rings' radii and damages
                { "0x07a0", { "explosion.centre_damage", "i32" } },
                { "0x07a4", { "explosion.edge_damage", "i32" } },
                { "0x07b4", { "explosion_rings.inner_radius", "i32" } },
                { "0x07b8", { "explosion_rings.mid_radius", "i32" } },
                { "0x07c0", { "explosion_rings.inner_damage", "i32" } },
                { "0x07c4", { "explosion_rings.mid_damage", "i32" } },
                { "0x07c8", { "explosion_rings.outer_damage", "i32" } },
                // the ballistic block +0x20 (0x4636140): gravity factor +0x20, flag u8 +0x48 (0x4041e40, 0x48547d0)
                { "0x0040", { "gravity_factor", "f32" } },
                { "0x0068", { "ballistic_u8@0", "" } },
            };
            // Damage by range. A record (0x28): i32 damage min 0, mid1 4, mid2 8, mid3 0xc, max 0x10
            // (0x46386d0 copies them out, scaled by the attachments' damage scales), f32 ranges 0x14
            // (end of max), 0x18 (end of mid1), 0x1c, 0x20 (0x464a150, scaled by the attachments'
            // range scale in 0x464cb80). 0x464c9e0 picks: distance < range_max -> max, else the first
            // mid whose range is > 0 and > distance, else min (0x4636740: the same record lerped
            // between max and min). A table holds 3 profiles of 3 records (profile * 0x78 + record *
            // 0x28, both chosen by the caller); 0x46386d0 takes the table at 0x70, at 0x1d8 in mode 1,
            // at 0x340 in mode 2 when u8 0x52c is set, the 3 records at 0x4a8 in mode 3. What the
            // modes, profiles and records stand for is not proven: they are numbered.
            const auto Record = [&F](int64_t At, const std::string& Prefix) {
                static const char* Ints[] = { "damage_min", "damage_mid1", "damage_mid2", "damage_mid3", "damage_max" };
                static const char* Floats[] = { "range_max_damage", "range_mid1", "range_mid2", "range_mid3" };
                for (int K = 0; K < 5; K++) F[std::format("0x{:04x}", At + K * 4)] = { Prefix + Ints[K], "i32" };
                for (int K = 0; K < 4; K++) F[std::format("0x{:04x}", At + 0x14 + K * 4)] = { Prefix + Floats[K], "f32" };
            };
            for (const auto& [Table, Name] : { std::pair<int64_t, const char*>{ 0x70, "" }, { 0x1d8, "mode1." }, { 0x340, "mode2." } })
                for (int P = 0; P < 3; P++)
                    for (int R = 0; R < 3; R++)
                    {
                        // the first record of the first profile of the main table: the plain names
                        const std::string Prefix = *Name == 0 && P == 0 && R == 0 ? "" : std::format("{}p{}.r{}.", Name, P, R);
                        Record(Table + P * 0x78 + R * 0x28, Prefix);
                    }
            for (int R = 0; R < 3; R++) Record(0x4a8 + R * 0x28, std::format("mode3.r{}.", R));
            // The damage multiplier of a hit location: 22 floats indexed by the hit location, whose
            // names are the game's table at 0xb8f0620 (0xb1805f0 returns one; 0x737b330 hashes them
            // in that order, 0x737ae40 turns a name back into its index); 0x4642180 gives the table at
            // 0x530, at 0x588 in mode 2 when u8 0x67a is set, at 0x5e0 in mode 3, and the callers
            // multiply by table[index] (0x74e4912, 0x737b23b, 0x77004c8)
            static const char* Locations[] = { "none", "helmet", "head", "neck", "torso_upper", "torso_lower", "right_arm_upper",
                                               "left_arm_upper", "right_arm_lower", "left_arm_lower", "right_hand", "left_hand",
                                               "right_leg_upper", "left_leg_upper", "right_leg_lower", "left_leg_lower", "right_foot",
                                               "left_foot", "gun", "shield", "armor", "soft" };
            for (const auto& [Table, Name] : { std::pair<int64_t, const char*>{ 0x530, "" }, { 0x588, "mode2." }, { 0x5e0, "mode3." } })
                for (int K = 0; K < 22; K++)
                    F[std::format("0x{:04x}", Table + K * 4)] = { std::string(Name) + "hit_multiplier_" + Locations[K], "f32" };
            return F;
        }
        // An animpkg's u16 ms times (block 0x18), read by 0x46556b0 at a byte offset. 0x2:
        // weaponfirstraisetime (0x462cc60). 0xac / 0xae: getweaponreloadtime (0x735cdf0) with an
        // empty / non-empty clip (0x4673070 / 0x4675450); 0xb0 / 0xb2 when traits 0x45b / 0x458
        // hold; player weapon state bits 21-23 pick the other sets
        static std::map<std::string, DumpField> AnimPkgFields()
        {
            const std::pair<int, const char*> Times[] = {
                { 0x002, "first_raise_time" },
                { 0x0ac, "reload_empty_time" },
                { 0x0ae, "reload_time" },
                { 0x0b0, "reload_empty_time.trait45b" },
                { 0x0b2, "reload_time.trait458" },
                { 0x12a, "reload_empty_time.state21" },
                { 0x220, "reload_empty_time.state21.trait45b" },
                { 0x11e, "reload_time.state21" },
                { 0x214, "reload_time.state21.trait458" },
                { 0x172, "reload_empty_time.state22" },
                { 0x268, "reload_empty_time.state22.trait45b" },
                { 0x166, "reload_time.state22" },
                { 0x25c, "reload_time.state22.trait458" },
                { 0x1c4, "reload_empty_time.state23" },
                { 0x2ba, "reload_empty_time.state23.trait45b" },
                { 0x1b8, "reload_time.state23" },
                { 0x2ae, "reload_time.state23.trait458" },
                // sprint to fire: 0x45891e0 waits max(0x522 - time since sprint end (ps 0x4c8), 0x524 -
                // time since super sprint end (ps 0x4d0)); 0x4678c80 / 0x467a360 read them (0x50e instead
                // of 0x522 when flag 0xb439c26 is off), 0x461f8d0 scales by tunables 0x5a9c
                { 0x522, "sprint_out_time" },
                { 0x524, "super_sprint_out_time" },
                { 0x50e, "sprint_out_time.flag_off" },
            };
            std::map<int, std::pair<std::string, std::string>> Words;   // word offset -> low, high names
            for (const auto& [At, Name] : Times)
            {
                auto& W = Words[At & ~3];
                (At & 2 ? W.second : W.first) = Name;
            }
            std::map<std::string, DumpField> F;
            for (const auto& [At, W] : Words)
                F[std::format("0x0018/0x{:04x}", At)] = { (W.first.empty() ? "_" : W.first) + "|" + (W.second.empty() ? "_" : W.second), "u16x2" };
            return F;
        }
        static std::map<std::string, DumpField> AttachmentFields()
        {
            return {
                { "0x0248", { "name", "" } },
                // weaponclipsize (0x4637d88, 0x4637e2c): the weapon's clip size * (1 + the sum of the
                // attachments' scale - 1), or the u32 at +8 of the block at 0x400 when one sets it
                { "0x0400", { "clip_size_override", "" } },
                { "0x0b90", { "clip_size_scale", "f32" } },
                // its blueprints (0x4635510: index k > 0 is the k-th of the list +0x30, count +0x38) and own
                // models: 0x46356d0 returns +0x270 (view) or +0x268 (world) for no blueprint
                { "0x0030", { "blueprints", "" } },
                { "0x0268", { "world_model", "hash" } },
                { "0x0270", { "view_model", "hash" } },
                // damage by range: the damage table override (first attachment; the tunables' 0x70 layout,
                // 0x46386d0 / 0x464a150), the per-record damage and range scale table (f32 x10 per record,
                // multiplied over the attachments), else the uniform range scale (0 none) and damage scale
                // (the modifier block 0x250->0xd8 +4)
                { "0x0408", { "damage_table_override", "" } },
                { "0x0408/0x0000", { "damage_min", "i32" } },
                { "0x0408/0x0004", { "damage_mid1", "i32" } },
                { "0x0408/0x0008", { "damage_mid2", "i32" } },
                { "0x0408/0x000c", { "damage_mid3", "i32" } },
                { "0x0408/0x0010", { "damage_max", "i32" } },
                { "0x0408/0x0014", { "range_max_damage", "f32" } },
                { "0x0408/0x0018", { "range_mid1", "f32" } },
                { "0x0408/0x001c", { "range_mid2", "f32" } },
                { "0x0408/0x0020", { "range_mid3", "f32" } },
                { "0x0410", { "damage_range_scales", "" } },
                { "0x0410/0x0000", { "damage_min_scale", "f32" } },
                { "0x0410/0x0004", { "damage_mid1_scale", "f32" } },
                { "0x0410/0x0008", { "damage_mid2_scale", "f32" } },
                { "0x0410/0x000c", { "damage_mid3_scale", "f32" } },
                { "0x0410/0x0010", { "damage_max_scale", "f32" } },
                { "0x0410/0x0014", { "range_max_damage_scale", "f32" } },
                { "0x0410/0x0018", { "range_mid1_scale", "f32" } },
                { "0x0410/0x001c", { "range_mid2_scale", "f32" } },
                { "0x0410/0x0020", { "range_mid3_scale", "f32" } },
                { "0x0b94", { "range_scale", "f32" } },
                // the fire time replacing the tunables' (0 none) and its scale (0x463a9b0)
                { "0x0bd8", { "fire_time_override", "i32" } },
                { "0x0250/0x00e0", { "fire_time_scale", "" } },
                { "0x0250/0x00d8", { "damage_scale", "" } },
                // the hit location multipliers replacing the weapon's (first attachment, 0x4642180)
                { "0x09d0", { "hit_multipliers_override", "" } },
                // penetration (0x4648ad0, 0x46489e0): {u8 level, f32 depth scale} replacing the weapon's, and
                // the level added (summed, clamped to [1, 6])
                { "0x0368", { "penetration_override", "" } },
                { "0x0368/0x0004", { "penetration_depth_scale", "f32" } },
                { "0x0cbc", { "penetration_level_add", "i32" } },
                // the perks it gives: u32 script string hashes (count u8 0xd79; builtins 0x752cc20, 0x752fdd0)
                { "0x0290", { "perks", "" } },
            };
        }
        // an attachmentblueprint (a cosmetic variant of an attachment): its name hash +0x40 (0x4635510
        // compares it), its models +0x70 (view) and +0x78 (world) (0x46356d0)
        static std::map<std::string, DumpField> AttachmentBlueprintFields()
        {
            return { { "0x0040", { "name", "hash" } }, { "0x0070", { "view_model", "hash" } }, { "0x0078", { "world_model", "hash" } } };
        }
        // a weaponblueprint (a weapon's variant): 0x4697c87 takes slot s's attachment at +0x40 + 8 s and
        // its attachmentblueprint at +0xc8 + 8 s (that blueprint's name hash looked up in the attachment's list)
        static std::map<std::string, DumpField> WeaponBlueprintFields()
        {
            std::map<std::string, DumpField> F;
            for (int S = 1; S < StatsLayout().SlotCount; S++)
            {
                F[std::format("0x{:04x}", 0x40 + 8 * S)] = { std::format("attachment_slot{}", S), "" };
                F[std::format("0x{:04x}", 0xc8 + 8 * S)] = { std::format("attachmentblueprint_slot{}", S), "" };
            }
            return F;
        }

    protected:
        const char* Profile() const override { return Family.Profile; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        // its images' records (IwctxReaders' layout) served from the zone's heads, the zone not read
        HeadSpec Heads() const override { return ModernIwHeads(); }
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override
        {
            if (K == DiskGame::Kind::Image) W = ModernIwImageWeight(Pos, GameBlackOps7::DxgiFormat);
        }
        const ICoDGame& LiveGame() const override { return LiveGames::Get(Family.LiveGame); }
        VirtualGameSession::Handlers Handlers() override
        {
            // the package index's names, its bo7_names.wni among them: names found for the game's
            // hashes in its own strings and the index's (cod-hash-recovery; the hash packages)
            IwctxReaders::LoadNameIndexes();
            IwctxReaders::LoadGameNames(Family.NamePackages);
            return { SlotString, DiskImage };
        }

        void Fixups() override
        {
            RegisterStrings();
            Served(true);
            // (the index asks what the zone itself defines: the zones beside a map are left out)
            // (nor does a sound reach them: 0.4 s of each one previewed)
            const auto* Asked = OpenedPartially() ? DiskGame::PartialScope::Wanted() : nullptr;
            const bool Sounds = Asked != nullptr && std::all_of(Asked->begin(), Asked->end(), [](const auto& A) { return A.K == DiskGame::Kind::Sound; });
            if (!Indexing && !Options.ZoneAlone && !Sounds) LoadBeside();
            Counter("lods_without_surfaces") += LinkLods();
        }
        // the zone's script strings, which name the anims' notetracks (by their hash)
        void RegisterStrings() const
        {
            std::string Error;
            if (const auto* Tables = ExportWriters::ZoneProfile(Profile(), Error))
                IwctxReaders::RegisterScriptStrings(IwctxReaders::ZoneStrings(Zone(), Tables->Profile.Dir));
        }
        // the transient zones served beside this one (ProcessReader's extra regions go with the session)
        void Served(bool On) override
        {
            if (On) Beside.Serve();
        }

        // a model by the name at 8 ("a::b" as a_b), anything else by its hash at 0
        std::string AssetName(DiskGame::Kind K, int64_t Pos) const override
        {
            // Pos may lie past this zone: an asset of a transient zone served beside it
            const uint64_t Address = Live().Addr((uint64_t)Pos);
            if (K == DiskGame::Kind::Model)
            {
                std::string N = CString(Get<uint64_t>(Address + ModelName));
                if (N.empty()) return GameBlackOps7::HashName("xmodel", Get<uint64_t>(Address));
                return Strings::Replace(N, "::", "_");
            }
            if (K == DiskGame::Kind::Image) return GameBlackOps7::HashName("ximage", Get<uint64_t>(Address));
            if (K == DiskGame::Kind::Video)
            {
                std::string N = Family.Movies.Name < 0 ? std::string() : CString(Get<uint64_t>(Address + Family.Movies.Name));
                return N.empty() ? IwctxReaders::MovieName(Get<uint64_t>(Address)) : N;
            }
            if (K == DiskGame::Kind::Anim) return GameBlackOps7::HashName("xanim", Get<uint64_t>(Address));
            if (K == DiskGame::Kind::Script) return GameBlackOps7::HashName("script", Get<uint64_t>(Address)) + ".gsc";
            if (K == DiskGame::Kind::Rawfile) return GameBlackOps7::HashName("rawfile", Get<uint64_t>(Address));
            if (K == DiskGame::Kind::Data) return GameBlackOps7::HashName("stringtable", Get<uint64_t>(Address));
            if (K == DiskGame::Kind::Camo)
            {
                // named by the index, else by its camo item's ref (the name the game hashes)
                const uint64_t Hash = Get<uint64_t>(Address) & 0x7FFFFFFFFFFFFFFFull;
                std::string N = GameBlackOps7::HashName("camo", Hash);
                if (N.rfind("camo_", 0) != 0) return N;
                const auto& Items = CamoItems();
                const auto It = Items.find(Hash);
                return It != Items.end() ? It->second.Ref : N;
            }
            return GameBlackOps7::HashName("xasset", Get<uint64_t>(Address));
        }
        // the NUL-terminated text at an address here or beside, "" when it is in neither
        std::string CString(uint64_t Address) const
        {
            std::string S;
            for (const uint8_t* P; S.size() < 4096 && (P = Locate(Address + S.size(), 1)) != nullptr && *P != 0;) S.push_back((char)*P);
            return S;
        }
        // localize (0x10, 0x3868f60): the key's hash at 0, the text at 8 encrypted with the string
        // cipher ([id 0x80-0xBF][b1][n], strings.cipher.txt from DecryptString 0x8c8ebd0); a text
        // the table cannot decrypt is left empty, and so is one a table rebuilt from the zones got
        // wrong, as its hash check proves (Modern Warfare 4's cipher chains some bytes on the one
        // before, which a rebuilt table cannot hold: half its texts; counted localize_hash_failed),
        // or that goes through a cell no checked string proves (localize_guessed: IWZone::LocalizedText).
        // Not with the exe-made table: the game hashes accented texts its own way
        void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const override
        {
            Key = GameBlackOps7::HashName("localize", At<uint64_t>(Image(), Pos));
            LocalizedText(StringAt(PointerAt(Pos + 8)), Text);
        }
        // every asset of a zone's list is inline here: references are by hash, never a header
        bool IsReference(DiskGame::Kind, const std::string&, int64_t) const override { return false; }
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            ZonekitZone::DefinesAt(Out);
            DefineImages(Out);
        }
        // its camos' display names, their weapons' and unlocks' texts (IwCamoItems), in its language zone
        void Labels(std::vector<LabelAsk>& Out) const override
        {
            const auto& Items = CamoItems();
            if (Items.empty()) return;
            const std::string Stem = fs::path(FastFilePath()).stem().string();
            const auto Localized = [](uint64_t H) { return GameBlackOps7::HashName("localize", H); };
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "camo")) continue;
                const auto It = Items.find(At<uint64_t>(Image(), I.Pos) & 0x7FFFFFFFFFFFFFFFull);
                if (It == Items.end()) continue;
                IwCamoItems::Asks({ DiskGame::Kind::Camo, AssetName(DiskGame::Kind::Camo, I.Pos) }, It->second, Stem, Localized,
                                  [&](const std::string& W) { return IwCamoItems::WeaponKeys(W, GameBlackOps7::HashIWAsset, Localized); }, Out);
            }
        }

    public:
        // ---- a map's transient zones (<zone>_*_tr.ff beside it), which the game loads after the
        // level: the world's vertices and most of its models live there. Each is walked with the bo7
        // tables, relocated where it is served (above this zone), and every reference the zones make
        // to each other resolved as the game's shared rewind table and asset pools would: by rewind
        // key (the low 60 bits of a loaded pointer) and by asset hash.
        IwBeside::Set Beside;         // the global zones (Before) and the transient zones, served beside
        bool Indexing = false;        // opened for the install index (ExportOptions::Indexing)

        // the bytes at an address of this zone or of a transient zone served beside it, null when
        // N bytes are not all there
        const uint8_t* Locate(uint64_t Address, uint64_t N) const
        {
            if (Live().Contains(Address) && Address - Live().Origin() + N <= Image().size()) return Image().data() + (Address - Live().Origin());
            return Beside.Locate(Address, N);
        }
        // which zone an address is in (the map debug file's)
        std::string ZoneOf(uint64_t Address) const
        {
            if (Live().Contains(Address)) return Name();
            for (const auto& S : Beside.All())
                if (Address >= S->Base && Address - S->Base < S->Bytes.size()) return S->Name;
            return "-";
        }
        template <class T>
        T Get(uint64_t Address) const
        {
            T V{};
            if (const uint8_t* P = Locate(Address, sizeof(T))) std::memcpy(&V, P, sizeof(T));
            return V;
        }
        // writes a pointer field (an address) with an address
        void Put(uint64_t Field, uint64_t Value)
        {
            if (Live().Contains(Field))
            {
                Live().Poke(Field - Live().Origin(), Value);
                return;
            }
            Beside.Put(Field, Value);
        }

    private:
        VirtualGameSession& Live() const { return const_cast<BO7Zone*>(this)->ZonekitZone::Live(); }

        // the live material reader, for the material and fx kinds, with the images another zone holds
        // (a name hash in the slot: named, the image kind takes them from there); slots {u8 semantic,
        // u8 image} 0x28 (count u8 0x68), images 0x30 (count u8 0x6d) as Black Ops 7's (Family.Material),
        // colour 44 and 0x47; emissive, opacity, transmittance and ramp 73, 74, 77, 26 (IwctxReaders::SlotMaterials)
        decltype(Treyarch::EffectZone::Material) Materials()
        {
            const auto& M = Family.Material;
            const IwctxReaders::MaterialSlots L{ M.Size, M.Slots, M.SlotCount, M.Images, M.ImageCount, { 44, 0x47 }, 73, 74, 77, 26 };
            return IwctxReaders::SlotMaterials(
                L, [M](uint64_t A) { return GameBlackOps7::ReadXMaterial(A, M); }, [this]() -> ByteView { return Image(); },
                [this](uint64_t A) { return Off(A); }, [](uint64_t V) { return GameBlackOps7::HashName("ximage", V); });
        }

        // the zones the game loads before a level (FastFile load order: code, global, then the
        // mode's ingame zones): their rewind keys and assets are what a level's references name
        // when they name nothing of the level's own (names, LOD surfaces, materials, images)
        std::vector<std::string> GlobalZones() const
        {
            const std::string N = ExportNaming::Lower(Name());
            std::vector<std::string> Out;
            if (!Family.LevelZones.empty())
                Out = Family.LevelZones;
            else if (N.compare(0, 3, "zm_") == 0)
                Out = { "code_pre_gfx", "code_post_gfx", "global", "global_stream_mp", "global_shared_mp", "ingame", "ingame_shared_mp", "ingame_zm" };
            else
                Out = { "code_pre_gfx", "code_post_gfx", "global", "global_base_mp", "global_stream_mp", "global_shared_mp", "ingame",
                        "ingame_base_mp", "ingame_shared_mp", "ingame_mp" };
            // each global zone's techsets (techsets_<zone>: the code zones have none)
            for (size_t K = 0, Count = Out.size(); K < Count; K++) Out.push_back("techsets_" + Out[K]);
            // and the level's own companions: its techsets, its sounds (ww_, then the language's)
            for (const char* Companion : { "techsets_", "ww_", "ens_" }) Out.push_back(Companion + N);
            return Out;
        }

        void LoadBeside()
        {
            if (!Lists("gfx_map")) return;
            // (where a map's zones beside take their time: time_beside_load_ms, _link_ms, _indexed_ms)
            auto T0 = std::chrono::steady_clock::now();
            const auto Tick = [&](const char* K) { const auto T = std::chrono::steady_clock::now(); Counter(std::string("time_beside_") + K + "_ms") += (size_t)std::chrono::duration_cast<std::chrono::milliseconds>(T - T0).count(); T0 = T; };
            // a partial open reads the zones beside only where its references reach
            Beside.Lazy = OpenedPartially();
            std::string Error;
            const auto* Loaded = ExportWriters::ZoneProfile(Profile(), Error);
            if (Loaded == nullptr) return;
            const fs::path Dir = fs::path(FastFilePath()).parent_path();
            const std::string Prefix = ExportNaming::Lower(Name()) + "_";
            std::vector<fs::path> Transient;
            std::error_code Ec;
            for (const auto& E : fs::directory_iterator(Dir, Ec))
            {
                const std::string F = ExportNaming::Lower(E.path().filename().string());
                if (F.size() > Prefix.size() + 6 && F.compare(0, Prefix.size(), Prefix) == 0 && F.compare(F.size() - 6, 6, "_tr.ff") == 0)
                    Transient.push_back(E.path());
            }
            std::sort(Transient.begin(), Transient.end());
            // the global zones first (they load first: their keys and assets only fill what the level
            // and its transient zones do not define, as a later load overrides an asset of the same
            // name), then the transient zones (Games/IW/IwBesideZones.h)
            std::vector<std::string> Globals, Transients;
            for (const auto& G : GlobalZones())
            {
                // beside the level, else in the install (a level copied out alone)
                if (ExportNaming::Lower(G) == ExportNaming::Lower(Name())) continue;
                for (const fs::path& From : { Dir, fs::path(Install), Install.empty() ? fs::path() : fs::path(BO7Family::HqRoot(Install, Family.Folder)) / Family.Folder })
                    if (!From.empty() && fs::exists(From / (G + ".ff"), Ec))
                    {
                        Globals.push_back((From / (G + ".ff")).string());
                        break;
                    }
            }
            for (const auto& P : Transient) Transients.push_back(P.string());
            // the map's _subset_ai zone (loaded with it), where MW4 keeps its spawn points (map_spawn_points)
            if (Family.SpawnPoints >= 0)
                if (const fs::path Ai = Dir / (Name() + "_subset_ai.ff"); fs::exists(Ai, Ec)) Transients.push_back(Ai.string());
            std::map<std::string, size_t> Counts;
            const uint64_t Above = Live().Origin() + Image().size();
            Beside.Load(Globals, *Loaded, Above, Counts, true);
            Beside.Load(Transients, *Loaded, Above, Counts);
            Tick("load");
            // the asset references of the indexed types no zone loaded defines, by type and hash
            std::set<std::pair<std::string, uint64_t>> Wanted;
            if (!Beside.Empty())
            {
                std::map<std::string, size_t> First;
                Beside.Link(Walk(), Live().Origin(), Zone(), Rules(), [this](uint64_t Field, uint64_t Value) { Put(Field, Value); }, First,
                            [&](const std::string&, uint64_t, uint64_t Value, const std::string& Type) {
                                if (std::find(std::begin(IndexedParts), std::end(IndexedParts), Type) != std::end(IndexedParts))
                                    Wanted.emplace(Type, Value & Rules().AssetHashMask);
                            }, WholeKeys(), WholeHashes());
                // (its link counts are the second pass's; the zones it read are counted)
                for (const auto& [K, N] : First)
                    if (K.starts_with("beside_")) Counts[K] += N;
            }
            // the zones that define them (other maps' transient zones, other modes' items), found in
            // the install index's parts, loaded after the global zones (filed last, as Before)
            Tick("link");
            if (!Wanted.empty()) LoadIndexed(Wanted, *Loaded, Above, Counts);
            Tick("indexed");
            if (!Beside.Empty())
            {
                // (an asset reference's type when the chain says it; the map debug file lists them all)
                std::map<std::string, size_t> UnlinkedTypes;
                std::vector<std::string> UnlinkedList;   // zone, field, value, type or key
                Beside.Link(Walk(), Live().Origin(), Zone(), Rules(), [this](uint64_t Field, uint64_t Value) { Put(Field, Value); }, Counts,
                            [&](const std::string& Zone, uint64_t Field, uint64_t Value, const std::string& Type) {
                                if (Type != "asset" && Type != "key") UnlinkedTypes[Type]++;
                                if (Maps::DebugFile()) UnlinkedList.push_back(std::format("{} {:x} {:016x} {}", Zone.empty() ? Name() : Zone, Field, Value, Type));
                            }, WholeKeys(), WholeHashes());
                if (FILE* Dbg = Maps::DebugFile())
                {
                    std::fprintf(Dbg, "[zones] %s: %zu zones beside (%zu global), %zu links across zones, %zu unresolved (%zu assets; %zu of the global zones' own)\n", Name().c_str(),
                                 Beside.All().size(), (size_t)std::count_if(Beside.All().begin(), Beside.All().end(), [](const auto& S) { return S->Before; }),
                                 Counts["links_across_zones"], Counts["refs_unresolved_across_zones"], Counts["refs_unresolved_across_zones_assets"],
                                 Counts["refs_unresolved_in_zones_before"]);
                    for (const auto& [Type, N] : UnlinkedTypes) std::fprintf(Dbg, "[zones]   unresolved %s: %zu\n", Type.c_str(), N);
                    for (const auto& L : UnlinkedList) std::fprintf(Dbg, "[unresolved] %s\n", L.c_str());
                }
            }
            Tick("link");
            for (const auto& [K, N] : Counts) Counter(K) += N;
            if (Beside.Empty()) return;
            Served(true);
        }

        // The zones the install index says define the Wanted references (its parts), the zones
        // giving the most first, none already loaded: loaded beside as Before zones. The index is
        // read (or built: this zone's session parked meanwhile) only when something is wanted.
        void LoadIndexed(const std::set<std::pair<std::string, uint64_t>>& Wanted, const ExportWriters::LoadedProfile& Loaded, uint64_t Above,
                         std::map<std::string, size_t>& Counts)
        {
            Counts["refs_wanted_from_index"] += Wanted.size();
            if (Owner == nullptr || Install.empty())
            {
                Counts["refs_wanted_no_index"] += Wanted.size();
                return;
            }
            std::string Error;
            Park();
            const auto Index = DiskGame::ZoneIndex::For(*Owner, Options, Install, IndexKey(), nullptr, nullptr, Error);
            Resume();
            if (!Index)
            {
                Counts["refs_wanted_no_index"] += Wanted.size();
                return;
            }
            std::set<std::string> Have{ ExportNaming::Lower(Name()) };
            for (const auto& S : Beside.All()) Have.insert(ExportNaming::Lower(S->Name));
            std::map<size_t, std::set<std::pair<std::string, uint64_t>>> Gives;
            for (const auto& W : Wanted)
                for (const size_t Z : Index->PartIn(W.first, W.second))
                    if (!Have.count(ExportNaming::Lower(fs::path(Index->Zones()[Z]).stem().string()))) Gives[Z].insert(W);
            std::set<std::pair<std::string, uint64_t>> Left = Wanted;
            std::vector<std::string> Paths;
            for (const size_t Z : IwBeside::Cover(std::move(Gives), Left))
            {
                std::vector<std::string> Found;
                std::string Why;
                if (Owner->ResolveZones(Install, { Index->Zones()[Z] }, Options, Found, Why) && !Found.empty()) Paths.push_back(Found.front());
            }
            Counts["refs_not_indexed"] += Left.size();
            Counts["zones_beside_from_index"] += Beside.Load(Paths, Loaded, Above, Counts, true);
            if (FILE* Dbg = Maps::DebugFile())
                std::fprintf(Dbg, "[zones] %s: %zu references wanted from the index, %zu zones loaded for them, %zu not indexed\n", Name().c_str(),
                             Wanted.size(), Paths.size(), Left.size());
        }

    public:
        // the asset types a map's references are looked up by in the install index (IDiskZone::Parts)
        static constexpr const char* IndexedParts[] = { "xmodelsurfs", "xmodel", "material", "image" };
        // What other zones name and this one holds: every instance of the IndexedParts types by its
        // name hash
        void Parts(std::vector<std::pair<std::string, uint64_t>>& Out) const override
        {
            const auto& R = Walk();
            for (const auto& I : R.Instances)
                if (I.Owner < R.OwnerNames.size() &&
                    std::find(std::begin(IndexedParts), std::end(IndexedParts), R.OwnerNames[I.Owner]) != std::end(IndexedParts))
                    Out.emplace_back(R.OwnerNames[I.Owner], At<uint64_t>(Zone(), I.Pos) & Rules().AssetHashMask);
            // the bodies its operator skins dress (a body exported alone finds its head here: CharacterHeadsElsewhere)
            for (const auto& [Body, Head] : SkinPairs()) Out.emplace_back(SkinBodyPart, Body);
        }
        std::string IndexKey() const override { return ZonekitZone::IndexKey() + Family.IndexSuffix; }

        // the install index's part naming a zone whose operator skins dress a body (by its hash)
        static constexpr const char* SkinBodyPart = "skin_body";
        // (body, head) model hashes of each operator skin of the zone (Spec::SkinType, SkinModels), both set
        std::vector<std::pair<uint64_t, uint64_t>> SkinPairs() const
        {
            std::vector<std::pair<uint64_t, uint64_t>> Out;
            if (Family.SkinType == nullptr || OpenedPartially()) return Out;
            const auto& R = Walk();
            const ByteView& Z = Zone();
            for (const auto& I : R.Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, Family.SkinType)) continue;
                for (const auto& [B, H] : Family.SkinModels)
                {
                    if (I.Pos + std::max(B, H) + 8 > (int64_t)Z.size()) continue;
                    const uint64_t Body = At<uint64_t>(Z, I.Pos + B) & Rules().AssetHashMask, Head = At<uint64_t>(Z, I.Pos + H) & Rules().AssetHashMask;
                    if (Body != 0 && Head != 0) Out.emplace_back(Body, Head);
                }
            }
            return Out;
        }
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeadsElsewhere(const std::vector<std::string>& Bodies) override;
        int64_t ModelBeside(const std::string& Name, std::string& Shown) override;

    private:
        bool BooksTried = false, MeshesTried = false;

        // The LODs of the models the run wants whose xmodelsurfs no zone loaded holds, outside a map
        // (whose global and transient zones LoadBeside loads): global_stream_mp's viewhands_base_iw8
        // names its surfaces by hash, global holds them. The zones the install index's parts say
        // hold them are loaded beside (LoadIndexed, the zone giving the most first), every reference
        // linked across them, and the LODs linked again. Once per zone, before the models are read.
        void LoadMeshesBeside(const DiskGame::Context& C)
        {
            if (MeshesTried || Indexing || Options.ZoneAlone || Lists("gfx_map")) return;
            MeshesTried = true;
            std::set<std::pair<std::string, uint64_t>> Wanted;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "xmodel") || !C.Wants(DiskGame::Kind::Model, AssetName(DiskGame::Kind::Model, I.Pos))) continue;
                const uint64_t Model = Live().Addr((uint64_t)I.Pos), Lods = Get<uint64_t>(Model + ModelLods);
                if (Locate(Lods, LodSize) == nullptr) continue;
                const int64_t N = Get<uint8_t>(Model + ModelLodCount);
                for (int64_t L = 0; L < N; L++)
                    if (const uint64_t Surfs = Get<uint64_t>(Lods + (uint64_t)(L * LodSize)); Surfs != 0 && Locate(Surfs, 0x48) == nullptr)
                        Wanted.emplace("xmodelsurfs", Surfs & Rules().AssetHashMask);
            }
            Counter("model_meshes_elsewhere") += Wanted.size();
            if (Wanted.empty()) return;
            std::string Error;
            const auto* Loaded = ExportWriters::ZoneProfile(Profile(), Error);
            if (Loaded == nullptr) return;
            std::map<std::string, size_t> Counts;
            LoadIndexed(Wanted, *Loaded, Live().Origin() + Image().size(), Counts);
            if (!Beside.Empty())
            {
                Beside.Link(Walk(), Live().Origin(), Zone(), Rules(), [this](uint64_t Field, uint64_t Value) { Put(Field, Value); }, Counts, {},
                            WholeKeys(), WholeHashes());
                Served(true);
                Counts["model_lods_unlinked_beside"] += LinkLods();
            }
            for (const auto& [K, N] : Counts) Counter(K) += N;
        }

        // The materials this zone's models name by hash and no zone loaded holds (a transient zone
        // alone: a weapon part's base materials): the zones the install index's parts say hold them,
        // the fewest first (IWZone::BookMaterialsElsewhere). Once, before the models are read.
        void BookMaterialsElsewhere()
        {
            // (a map's zones beside resolve its references already)
            if (BooksTried || Indexing || (Lists("gfx_map") && !Beside.Empty())) return;
            BooksTried = true;
            std::set<uint64_t> Wanted;
            const auto& R = Walk();
            for (size_t K = 0; K < R.BackRefs.size(); K++)
            {
                const auto& [Field, Value] = R.BackRefs[K];
                const auto Type = K < R.BackRefIsAsset.size() && R.BackRefIsAsset[K] ? R.RefTypes.find(Field) : R.RefTypes.end();
                if (Type != R.RefTypes.end() && Type->second < R.OwnerNames.size() && R.OwnerNames[Type->second] == "material" &&
                    Locate(Live().Addr((uint64_t)Field), 8) != nullptr && !Mapped(Get<uint64_t>(Live().Addr((uint64_t)Field))))
                    Wanted.insert(Value & Rules().AssetHashMask);
            }
            // Material (Family.Material; Black Ops 7's 0x78): slots {u8 semantic, u8 image} 0x28 (count u8
            // 0x68), image pointers 0x30 (count u8 0x6d); its techset 0x20 and sort key u8 0x67, its alpha mode
            IWMaterialBooks::Layout L;
            L.Profile = Profile();
            L.Hashed = true, L.HashMask = Rules().AssetHashMask;
            const auto& M = Family.Material;
            L.ImageCount = M.SlotCount, L.Slots = M.Slots, L.Images = M.Images, L.TableCount = M.ImageCount, L.Techset = M.Techset, L.SortKey = M.SortKey;
            const std::vector<uint64_t> Hashes(Wanted.begin(), Wanted.end());
            IWZone::BookMaterialsElsewhere(
                Hashes.size(), [&](const DiskGame::ZoneIndex& Index, size_t K) { return Index.PartIn("material", Hashes[K]); }, false, L);
        }
        // whether an address is served: this zone's or a zone's beside
        bool Mapped(uint64_t Address) const { return Locate(Address, 1) != nullptr; }
        // a texture slot on an image of a zone beside (a map's global or transient zone)
        bool ImageBeside(uint64_t Address) const override { return Beside.Holds("image", Address); }

        // the game's load-time copy lod.surfs = lod.modelSurfs->surfs (DB_ModelFixup), for every
        // LOD whose xmodelsurfs is here or in a zone served beside; the others are left without
        // surfaces (counted, the global zones' own models apart)
        size_t LinkLods()
        {
            size_t Unlinked = 0;
            const auto Link = [&](uint64_t Model, bool Count) {
                const uint64_t Lods = Get<uint64_t>(Model + ModelLods);
                if (Locate(Lods, LodSize) == nullptr) return;
                const int64_t N = Get<uint8_t>(Model + ModelLodCount);
                for (int64_t L = 0; L < N; L++)
                {
                    const uint64_t Lod = Lods + (uint64_t)(L * LodSize);
                    const uint64_t Surfs = Get<uint64_t>(Lod);
                    const uint64_t Data = Locate(Surfs, 0x48) ? Get<uint64_t>(Surfs + ModelSurfsSurfs) : 0;
                    if (Locate(Data, 1) == nullptr)
                    {
                        Unlinked += Count;
                        continue;
                    }
                    Put(Lod + LodSurfs, Data);
                }
            };
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "xmodel")) Link(Live().Addr((uint64_t)I.Pos), true);
            for (const auto& S : Beside.All())
                for (const auto& I : S->R.Instances)
                    if (I.Owner < S->R.OwnerNames.size() && S->R.OwnerNames[I.Owner] == "xmodel") Link(S->Base + (uint64_t)I.Pos, !S->Before);
            return Unlinked;
        }

        static std::unique_ptr<XImageDDS> DiskImage(const XImage_t& Image)
        {
            return ServedZone<BO7Zone>() == nullptr ? nullptr : GameBlackOps7::LoadXImage(Image);
        }

        void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T)
        {
            ImageList L;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "image")) L.Order.push_back(I.Pos);
            // a map's transient zones' images too, by their address past this zone (Pos = address - origin);
            // the global zones' only for a selection (the map's textures): the rest are theirs to export
            for (const auto& S : Beside.All())
                for (const auto& I : S->R.Instances)
                    if ((!S->Before || C.Only != nullptr) && I.Owner < S->R.OwnerNames.size() && S->R.OwnerNames[I.Owner] == "image")
                        L.Order.push_back((int64_t)(S->Base + (uint64_t)I.Pos - Live().Origin()));
            L.NameAt = 0;
            // the header past its hash (format, sizes, the mips' package keys), the in-zone pixels, the extension
            L.KeyOf = [this](int64_t Pos, const std::string& Extension) {
                uint64_t H = 0xcbf29ce484222325ull;
                const auto Mix = [&H](const uint8_t* P, uint64_t N) {
                    for (uint64_t K = 0; P != nullptr && K < N; K++) H = (H ^ P[K]) * 0x100000001b3ull;
                };
                const uint64_t Address = Live().Addr((uint64_t)Pos);
                Mix(Locate(Address + 8, 0x38), 0x38);
                const uint64_t MipCount = Get<uint8_t>(Address + 0x2e) & 0xF;
                Mix(Locate(Get<uint64_t>(Address + 0x30), MipCount * 24), MipCount * 24);
                const uint32_t Size = Get<uint32_t>(Address + 0x18);
                Mix(Locate(Get<uint64_t>(Address + 0x38), Size), Size);
                Mix((const uint8_t*)Extension.data(), Extension.size());
                return H ? H : 1;
            };
            L.Decode = [this](int64_t Pos, const std::string& Name) {
                return GameBlackOps7::LoadXImage(XImage_t(ImageUsageType::Unknown, 0, Live().Addr((uint64_t)Pos), Name));
            };
            // (where its pixels were looked for, its format and size: what tells a reader's gap from
            // an image the install lacks)
            L.FailWhy = [this](int64_t Pos) {
                const uint64_t A = Live().Addr((uint64_t)Pos);
                const uint8_t Format = Get<uint8_t>(A + 0x2a);
                return std::format("{} (format {}, dxgi {}, {}x{}, {} bytes in zone)", Get<uint64_t>(A + 0x38) != 0 ? "in zone" : "streamed", Format,
                                   GameBlackOps7::DxgiFormat(Format), Get<uint16_t>(A + 0x20), Get<uint16_t>(A + 0x22), Get<uint32_t>(A + 0x18));
            };
            // streamed, and none of its mip levels' keys ({u64 key, ...} 24 bytes each at 0x30, count
            // u8 0x2e & 0xf) is in a package the install holds: the game streams it on demand, or a
            // pack is not installed. Not a reader's failure
            L.Absent = [this](int64_t Pos) {
                const uint64_t A = Live().Addr((uint64_t)Pos);
                const uint64_t Mips = Get<uint64_t>(A + 0x30);
                const uint32_t Count = Get<uint8_t>(A + 0x2e) & 0xF;
                if (Get<uint64_t>(A + 0x38) != 0 || Mips == 0 || Count == 0) return std::string();
                if (LacksPackages()) return std::string(StreamedNoInstall);
                for (uint32_t K = 0; K < Count; K++)
                    if (CoDAssets::InPackages(Get<uint64_t>(Mips + K * 24))) return std::string();
                return std::string("streamed: none of its mip levels is in a package of the install (a texture the game streams on demand, "
                                   "or a pack not installed; ") + CoDAssets::GamePackageCache->Describe() + ")";
            };
            L.Prefetch = [this](const std::vector<int64_t>& Positions, const std::function<bool(size_t, size_t)>& Progress) {
                std::vector<uint64_t> Images;
                for (const int64_t Pos : Positions) Images.push_back(Live().Addr((uint64_t)Pos));
                IwctxReaders::PrefetchImages(Images, Progress);
            };
            L.OnePerName = true;
            ExportImageList(C, T, L);
        }
    };

    const IwWeaponStats::Layout& BO7Zone::StatsLayout()
    {
        static const IwWeaponStats::Layout L = [] {
            IwWeaponStats::Layout L;
            // weapon: name 8, definition 0x20, display name 0x40; the attachment slots weapon +0x80 +
            // slot * 0x10 (0x46843b0 reads the list through 0xec8a200)
            L.WeaponName = 8, L.WeaponDef = 0x20, L.WeaponDisplay = 0x40, L.Slots = 0x80, L.SlotCount = 17;
            // definition: class u8 0x1afb (weaponclass 0x74e41b0 -> 0x46542a0, names 0xec874d0), base
            // animation package 0x350, the tunables sets 0x1b18 / 0x1b20 / 0x1b28 (0x460f300 picks one into
            // 0x1b30), the animation package overrides 0x60 / count 0x1838 (0x464aab0)
            L.DefClass = 0x1afb, L.DefAnimPkg = 0x350, L.DefSets = 0x1b18, L.DefSetCount = 0x1b20, L.DefSetTags = 0x1b28, L.DefTunables = 0x1b30,
            L.DefOverrides = 0x60, L.DefOverrideCount = 0x1838;
            // tunables: see Columns below
            L.FireTime = 0x5cd4, L.BurstCount = 0x5d1c, L.StartAmmo = 0x5d34, L.StartAmmoOverride = 0x5d38, L.ClipSize = 0x5d48, L.MaxAmmo = 0x5d44,
            L.MaxAmmoByClips = 0x5e13, L.FireType = 0x5dfc, L.AdsTime = 0x5dac, L.AdsOutTime = 0x5db0, L.ReloadType = 0x5e46,
            L.ExplosionRadius = 0x794, L.ExplosionRadiusAlt = 0x7bc, L.ExplosionAlt = 0x7f4, L.MuzzleVelocity = 0x30, L.Damage = 0x70, L.Hit = 0x530,
            L.SprintOutScale = 0x5a9c, L.SprintSpeedScale = 0x5c14, L.SuperSprintSpeedScale = 0x5c28, L.ProneSpeedScale = 0x5c08;
            // burst delay f32 0x5a50 (0x4637000), move scales 0x5bf0 / 0x5bfc (0x43a05e0, 0x43a28f0), the
            // magazines of reserve i32 0x5d60 (0x46690c0), the explosion's damages 0x7a0 / 0x7a4 and three
            // rings 0x7b4.. (0x4639d80), the ballistic block 0x20 (0x4636140): flag u8 +0x48 (0x48547d0),
            // gravity factor f32 +0x20 x the 386 in/s2 dvar (0x4041e40, registered 0x42ac8a4)
            L.BurstDelay = 0x5a50, L.MoveSpeedScale = 0x5bf0, L.AdsMoveSpeedScale = 0x5bfc, L.ReserveClips = 0x5d60, L.ExplosionDamage = 0x7a0,
            L.ExplosionRings = 0x7b4, L.BallisticBlock = 0x20, L.BallisticFlag = 0x48, L.BallisticGravity = 0x20, L.GravityInches = 386.0f;
            // attachment: name 0x248, clip 0xb90 / 0x400, modifiers 0x250, ADS override 0x458, explosion 0x578
            L.AttachmentName = 0x248, L.AttClipScale = 0xb90, L.AttClipOverride = 0x400, L.AttModifiers = 0x250, L.AttAdsOverride = 0x458,
            L.AttExplosion = 0x578, L.AttExplosionAlt = 0x28;
            // attachment: burst delay i32 * 0x5e0 (not when u8 0xd75 is 1 and it is not the weapon's
            // active alternate: 0x4637124), its scale block 0x250->0xe8 (+4, 0x46199e0); explosion block
            // damages +0xc / +0x10, rings +0x20.., ring flag +0x60 (0x462c460); ballistic block 0x620 (0x4636140)
            L.AttBurstDelay = 0x5e0, L.AttAltMode = 0xd75, L.AttBurstDelayScale = 0xe8, L.AttExplosionDamage = 0xc, L.AttExplosionRings = 0x20,
            L.AttExplosionFlag = 0x60, L.AttBallistic = 0x620;
            // attachment, damage by range (0x46386d0 damages, 0x464a150 ranges): the damage table override
            // 0x408 (the tunables' 0x70 table's layout, first attachment), the scale table 0x410 (f32 x10 per
            // record: 5 damage scales, 5 range scales; mode 1 at +0x78, mode 2 at +0xf0 when u8 +0x168),
            // else the modifier block 0x250->0xd8 +4 (every damage) and f32 0xb94 (every range, 0 none);
            // hits: the first attachment's 22 multipliers at 0x9d0 (0x4642180); penetration: block 0x368 {u8
            // level, f32 depth scale} (0x4648ad0, 0x46489e0) and i32 0xcbc added to the level, clamped to
            // [1, 6]; perks: u32 script string hashes at 0x290, count u8 0xd79 (the builtins 0x752cc20,
            // 0x752fdd0 return / test them)
            L.AttDamageTable = 0x408, L.AttDamageScales = 0x410, L.AttDamageScale = 0xd8, L.AttRangeScale = 0xb94, L.AttHit = 0x9d0,
            L.AttPenetration = 0x368, L.AttPenetrationAdd = 0xcbc, L.AttPerks = 0x290, L.AttPerkCount = 0xd79;
            // weapon penetration: level u8 weapon_def 0x1a40 (0x4648ad0; 0 none, shotguns 1, SMGs and
            // pistols 2, rifles 3, LMGs and snipers 4), depth scale f32 weapon 0x488 (0x46489e0)
            L.DefPenetration = 0x1a40, L.WeaponPenetrationScale = 0x488, L.PenetrationMax = 6;
            // fire time (0x463a9b0, under weaponfiretime 0x74e44ff and the stats UI 0x4ced493): the first
            // attachment's i32 0xbd8 when not 0 (not an alternate mode's: u8 0xd75), then x (1 + sum of the
            // modifier block 0x250->0xe0 +4 - 1)
            L.AttFireTime = 0xbd8, L.AttFireTimeScale = 0xe0;
            // the shot cycle (RVAs of exe 0x6adb2260): fire delay i32 0x5cd8 (0x4679220; attachment block
            // 0x5e8 +4, scale f32 *0x5f8), bolt action u8 0x5dfd (0x46932a0; attachment block 0x3d8 +0x35)
            // and rechamber package u16 0x0c (0x46a12e0, state 0x1c 0x45f4950); charge kind u8 0x5dee
            // (0x46b33e0), time f32 0x5aac (0x46b2df0, x attachment f32 0xd40), fraction f32 0x5ad0
            // (0x46b26a0), waits f32 0x5abc / 0x5ab8 (0x46b2d00 / 0x46b2ca0, set by 0x45e7300); attachment
            // block 0x588 +0xb8 / +0x90 / +0xa0 / +0x9c (the first holding it, 0x46b1990)
            // u8 0x5dff (0x46a1300; of the bolt weapons, set on the CBRS-3 only, with 0x5dfe): its reload end
            // chambers at once (0x461b336 -> 0x461b480) and it fires at its fire time (691 rpm = 86 ms), so no
            // rechamber between shots; how a shot keeps its chamber full is not traced
            L.FireDelay = 0x5cd8, L.BoltAction = 0x5dfd, L.BoltReloadOnly = 0x5dff, L.PkgRechamber = 0x0c, L.ChargeKind = 0x5dee, L.ChargeTime = 0x5aac,
            L.ChargeFraction = 0x5ad0, L.ChargeCooldown = 0x5abc, L.ChargeCooldownAlt = 0x5ab8;
            L.AttFireDelay = 0x5e8, L.AttFireDelayAt = 4, L.AttFireDelayScale = 0x5f8, L.AttBolt = 0x3d8, L.AttBoltAt = 0x35, L.AttCharge = 0x588,
            L.AttChargeKind = 0xb8, L.AttChargeTime = 0x90, L.AttChargeCooldown = 0xa0, L.AttChargeCooldownAlt = 0x9c, L.AttChargeScale = 0xd40;
            // the order every stat getter gathers the attachments in (0x4653b20 / new 0x4683e70 walks the
            // 17-byte table 0xb43fe10 / 0xb4a4a70): the first holding a field wins
            L.SlotOrder = { 0, 5, 10, 11, 13, 16, 9, 8, 7, 6, 12, 4, 3, 2, 1, 14, 15 };
            // the alternate mode: slot 12's attachment (weapon +0x140, 0x46501b0 / 0x4680500). In the gather,
            // with u8 0xd91 = 0 it counts only while the weapon's mode is active and its u8 0xd80 is set, then
            // first, and alone unless u8 0xd8b is set or its block 0x3d8 is null or has u8 +0x3b set
            L.AltSlot = 12, L.AttAltActive = 0xd80, L.AttAltWithOthers = 0xd8b, L.AttAltNormal = 0xd91, L.AttAltBlock = 0x3d8, L.AttAltBlockKeep = 0x3b;
            // clip (0x4637c90 / 0x4667fe0): the first override (block 0x400 +8 >= 0) replaces the base clip,
            // then the scale applies; max ammo (0x46690c0 / 0x4699410): the first attachment's block 0x400
            // decides (u8 +0x2c by magazines with i32 +0xc magazines when > 0, else i32 +0 when >= 0), the
            // f32 0xb8c scales a max ammo (1 + sum(scale - 1))
            L.ClipOverrideScaled = true, L.AttMaxAmmoScale = 0xb8c, L.AttAmmoMax = 0, L.AttAmmoReserve = 0xc, L.AttAmmoByClips = 0x2c;
            // pellets a shot (0x4676de0 / 0x46a7130, called by the stats UI 0x4cecd8d and the shot code
            // 0x7340ff0): tunables i32 0x5d4c, replaced by the first attachment's block 0x400 i32 +0x14 >= 0
            // (a turret of fire type 5 fires 1; a beam weapon's count is clamped to 7 at load, 0x460f52c)
            L.Pellets = 0x5d4c, L.AttAmmoPellets = 0x14;
            // the shot fires them only for the spread class (0x7340fd2 -> 0x4680e40 / new 0x46b1190); the class
            // getter 0x46542a0 / 0x46845f0 takes the first attachment's u8 0xd80 when not 0 (slugs: 1, rifle)
            L.AttClass = 0xd80, L.SpreadClass = 5;
            // Zombies Pack-a-Punch (ingame_zm's weaponmetadataentry bundles; none of the keys is a constant
            // of the exe: the scripts read them): weapon, zombiebaseattachment, zombiepapattachment,
            // zombiepap4attachment, the variants array (a5d70502eceae270) {baseattachment,
            // papattachmentvariant, pap4attachmentvariant}
            L.PapBundleType = "weaponmetadataentry";
            const uint64_t PapKeys[8] = { 0xa0b610205f2c6e01ull, 0x1ba9d7e8bafa035full, 0xc806ac2759d0d7c9ull, 0xc6131e7d74c41955ull,
                                          0xa5d70502eceae270ull, 0xd7eb5a64a49de165ull, 0x9d9d89faa4c054dcull, 0x6096090b32ee005cull };
            std::copy(std::begin(PapKeys), std::end(PapKeys), L.PapKeys);
            // weapon.weaponcustomsettings (the script field 983195104a0f8848 of the weapon object's getter
            // table 0xb50e920; its getter 0x7559b00, new exe, takes the weapon's definition from 0xecf7960 by
            // index and pushes the script bundle at definition +0x308, its key table at +0x10). The Zombies
            // damage (scripts) scales a weapon's damage by Pack-a-Punch level: its weaponmetadataentry's
            // scales (keys of levels 1-4), else the weapon list's (weaponmetadata: weaponslist c043d76f186a5ce2,
            // each item's weaponmetadataentry 32158a4372d3e898, the pap_settings scales of levels 1-4)
            L.DefCustomSettings = 0x308;
            L.PapListType = "weaponmetadata";
            const uint64_t EntryScales[4] = { 0x75ee7bb14e25beabull, 0x58cdd29511c601aaull, 0x37efa1780e2cab49ull, 0x2a57746fa2ae0d50ull };
            std::copy(std::begin(EntryScales), std::end(EntryScales), L.PapEntryScales);
            const uint64_t ListKeys[6] = { 0xc043d76f186a5ce2ull, 0x32158a4372d3e898ull, 0x683b0f8d5fd845dfull,
                                           0x31f30fcfdb318b66ull, 0x989589f6e32526b9ull, 0xdca438c5896050c0ull };
            std::copy(std::begin(ListKeys), std::end(ListKeys), L.PapListKeys);
            L.CustomSettingsNotes =
                "\n\nweapon_custom_settings/<weapon>.json\n"
                "-------------------------------------\n"
                "One file per weapon whose definition names a custom settings bundle (definition +0x308: what the\n"
                "scripts read as weapon.weaponcustomsettings; getter 0x7559b00 in the exe 0x6adb2260). Needs the\n"
                "bundles kind in the same --out (--type weaponstats,bundles). Each field: name (null when only its\n"
                "hash is known), key_hash (FNV-1a 64 of the lower-case name), script_hash (the scripts' var_<hash>),\n"
                "type, value; a struct's fields under fields, an array's under elements. The values' units and\n"
                "meanings are the scripts' (not on disk): not given. linked: the weapons and attachments the\n"
                "settings name, a weapon with its damages (weapon_stats.csv, first set). pack_a_punch: levels 0-4,\n"
                "the slot 0 attachment of each (weaponmetadataentry: base, pap for 1-3, pap4 else pap for 4), the\n"
                "weapon_attachments.csv stats that differ from level 0, and the damage scale the Zombies damage\n"
                "applies (the entry's own, else each weapon list's pap_settings scale; which list applies is the\n"
                "game mode's).";
            // compatibility (0x46143c0 / 0x4644710 (A, B, slot of B) is true when A's u32 lists name B):
            // B's u32 0xb48 (its group) in A's 0x280 (count u8 0xd77), B's u32 0xb30 (the low 32 bits of its
            // name's script string hash) in A's inline 0x298 (count u8 0xd7a), the id of B's slot (0x4635ca0 /
            // 0x4665ff0: table 0xb4400d0 / 0xb4a4cc0 of 17 script strings, filled at start from the names
            // below by 0x75d5bb0 / 0x7605ef0) in A's 0x288 (count u8 0xd78). The weapon build 0x4614550 /
            // 0x46448a0 drops A then (0x461515f). The attachments it brings: inline 0x120, 16 bytes each
            // {u64 attachment id, ...}, count u8 0x230 (0x4612510 / 0x4642860)
            L.AttGroup = 0xb48, L.AttSelfId = 0xb30, L.AttExGroups = 0x280, L.AttExGroupCount = 0xd77, L.AttExSlots = 0x288, L.AttExSlotCount = 0xd78,
            L.AttExIds = 0x298, L.AttExIdCount = 0xd7a, L.AttBrings = 0x120, L.AttBringCount = 0x230;
            L.SlotNames = { "gametype", "receiver", "frontpiece", "backpiece", "magazine", "override", "muzzle", "reargrip", "trigger",
                            "extra", "scope", "scopealt", "underbarrel", "modifier", "conversionkit", "dynamic", "other" };
            L.SlotId = [](const std::string& Name) { return (uint32_t)IwctxReaders::ScriptStringHash(Name); };
            // animation package: its anim table +0x10 (0x4689470: count i64 +0x250, sorted u16 ids
            // +0x258, xanim pointers +0x268 of the same index)
            L.PkgAnims = 0x10, L.PkgAnimCount = 0x250, L.PkgAnimIds = 0x258, L.PkgAnimXanims = 0x268;
            L.AnimName = [](uint64_t Hash) { return GameBlackOps7::HashName("xanim", Hash); };
            // the default parts: 0x4697c87 takes slot s's attachment from the weapon blueprint (+0x40 + 8 s)
            // and, with none, from the weapon (+0x3a0 + 8 s); 0x46356d0 gives an attachment's model with
            // no blueprint: +0x270 the view model, +0x268 the world model (xmodel name hashes)
            L.DefaultAttachments = 0x3a0, L.AttWorldModel = 0x268, L.AttViewModel = 0x270;
            L.ModelName = [](uint64_t Hash) { return PartModelName(Hash); };
            // animation package (0x46556b0 reads its block 0x18 at a byte offset)
            L.PkgBlock = 0x18, L.PkgFirstRaise = 0x2, L.PkgReloadEmpty = 0xac, L.PkgReload = 0xae, L.PkgSprintOut = 0x522, L.PkgSuperSprintOut = 0x524,
            L.PkgRaise = 0x30a, L.PkgDrop = 0x308, L.PkgRaiseQuick = 0x328, L.PkgReloadAdd = 0xb4, L.PkgReloadEmptyAdd = 0xb6, L.PkgReloadStart = 0xc8,
            L.PkgReloadEnd = 0xf8;
            // 0xffff is the package's "no time": the override search skips an entry holding it
            // (0x46557c5); a base package's 0xffff is left out (empty), not written as 65535
            L.PkgFfffIsNone = true;
            // suit (type 0x51, 0x4528a40): name hash 0x20, sprint 0xe18 (0x43cde50), super sprint 0xe78 (0x43a28f0)
            L.SuitId = 0x20, L.SuitSprint = 0xe18, L.SuitSuperSprint = 0xe78;
            // gametype settings keys: the tunables tag 0x4611a20 hands 0x460f300, the suit 0x4528930 maps
            // to the player's suit; an attachment's info bundle (type 76db25c2b8532150): its attachment
            // asset and display name (a localize hash)
            L.TagKey = 0x65811ecb02190e17ull, L.SuitKey = 0x9465580f7953cea8ull, L.AttachmentKey = 0x3be72d7e1d0b16e5ull,
            L.NameKey = 0xc4bcadba8e631b86ull;
            L.TagNames = { "default", "t10_br", "t10_zm", "t10_mp", "t10_ob", "t10_cp" };
            // 0xb3dfed8, the speed the weapon stats UI (0x4ced840) starts from
            L.BaseSpeed = 190.0f;
            L.MpSuit = "sat_defaultsuit_mp";
            L.NameHash = [](const std::string& Name) { return GameBlackOps7::HashIWAsset(Name); };
            L.Title = "Black Ops 7 weapon stats";
            L.Columns =
                "\nA value its zone was not read for stays empty: the guns are in global_stream_mp and\n"
                "global_stream_cfwd_mp, their animation packages (reload, raise, sprint-to-fire) in ingame_shared_mp, the\n"
                "suits and game-mode settings in global_shared_mp, the display names in ens_global. Export those zones\n"
                "into the same --out (a .txt list of zone paths works) and the table is rebuilt from every facts file.\n\n"
                "Columns and units\n"
                "- set: the tunables set (weapon_def 0x1b18[set-1]). tags: the set's mode tags (FNV-1a 64 names). The\n"
                "  game picks the set whose tags hold the gametype settings' tag (0x460f300); the set tagged 'default'\n"
                "  is the fallback. t10_br is the tag of the Warzone settings (suit sat_newsuit_wz), t10_zm of Zombies.\n"
                "- fire_time_ms: tunables 0x5cd4 (weaponfiretime). rpm = 60000 / fire_time_ms.\n"
                "- The shot cycle (RVAs of exe 0x6adb2260). fire_delay_ms: i32 0x5cd8 (0x4679220; 0x5cdc instead when >= 0\n"
                "  and f32 0x5a94 >= a player value of 0x478ce80, 0x5ce0 in an alternate state: neither named): the weapon state 0x1a before the shot\n"
                "  (0x45ab436), once per trigger pull (ps+0x2c bit 22, cleared at 0x45ab752 only with the trigger released):\n"
                "  shot_interval_ms leaves it out for automatics (fire type 0) held down. rechamber_ms: package u16 0x0c (0x46a12e0) when u8 0x5dfd, bolt action, is set (0x46932a0):\n"
                "  state 0x1c after the fire time when the chamber is empty (0x45f4950, 0x45bc680), else empty; 0 when u8\n"
                "  0x5dff is set (the CBRS-3: chambered at the reload's end, 0x461b480; 691 rpm = its 86 ms fire time).\n"
                "  Not scaled here by the rechamber perks of 0x467c030 (x 0.8 / 0.7 dvars). charge_ms / charge_cooldown_ms, written when the\n"
                "  charge kind u8 0x5dee is not 0 (0x46b33e0): the charge fills in f32 0x5aac s (0x46b2df0) while the weapon\n"
                "  state is 0x54 / 0x55 (0x45eabe0) and a shot needs f32 0x5ad0 of it (0x45e9580): charge_ms = 1000 x\n"
                "  0x5aac x 0x5ad0, as the stats UI adds it (0x4d1d540). After a full charge's shot, 0x45e9660 clears it\n"
                "  (0x45e91a0) and 0x45e7300 sets the wait ps+0x5e4 = 1000 x f32 0x5abc (else 0x5ab8; max 0x3fff ms); the\n"
                "  next charge waits for it (0x45e8fb0) and for the fire time (0x4609d7c: the larger). shot_interval_ms =\n"
                "  fire_delay + charge (kinds 4, 5, 6, 8, 9, 10: a charge per shot) + max(fire_time, charge_cooldown) +\n"
                "  rechamber: the time between two shots of one magazine (no reload, no trigger release, no burst delay,\n"
                "  no perk). The A.R.C. M1 (kind 6): 600 + max(100, 2000) = 2600 ms.\n"
                "- burst_count: 0x5d1c (weaponburstcount). fire_type: u8 0x5dfc (an attachment's +0x318 overrides it):\n"
                "  0 auto (weaponisauto), 2 burst (weaponburstcount returns the count only for 2), 5 beam (weaponisbeam),\n"
                "  1, 3, 4 semi-auto (weaponissemiauto). 3 fires two rounds a trigger pull when tunables 0x5d18 <= 0\n"
                "  (0x45f84ec); 4 is grouped with 3 in 0x45da0ba and 0x45f9e93, not told apart further. The builtins also\n"
                "  check the weapon's ammo kind, not reproduced.\n"
                "- burst_delay_ms: the wait after a burst, floor(f32 0x5a50 + 0.5) (0x4637000; 0x45f59b0 puts it in the\n"
                "  weapon timer ps+0x5a0 when a burst weapon's firing state 0x1b ends). Held by every weapon (200 on\n"
                "  most), used by burst weapons (fire type 2) only.\n"
                "- clip_size: 0x5d48. start_ammo: 0x5d38 when not 0, else 0x5d34. max_ammo: 0x5d44 (weaponmaxammo with\n"
                "  no attachment, no perk); when u8 0x5e13 is set the reserve counts magazines: clip_size x i32 0x5d60\n"
                "  (0x46690c0 -> 0x4637c90 x 0x5d60).\n"
                "- reload_ms, reload_empty_ms, first_raise_ms: the base animation package (weapon_def 0x350), u16 0xae,\n"
                "  0xac and 0x2 of its time block (getweaponreloadtime, weaponfirstraisetime), before attachments and perks.\n"
                "  A package time of 0xffff is none (the override search skips it, 0x46557c5): its cell, and the\n"
                "  sprint-to-fire times computed from it, stay empty (the base getter returns it unchanged).\n"
                "- reload_add_ms (u16 0xb4, 0x4671060) and reload_empty_add_ms (u16 0xb6, 0x46715c0): the reload state\n"
                "  (0x45a66d0) takes the reload time (weapon anim 0x14, ammo left) or the empty one (0x15), and the matching\n"
                "  add time, and stores min(add, reload) as the reload's second timer (ps+0x5a4, 0x4676db0): when the rounds\n"
                "  enter the magazine (the consumer of that timer is not traced).\n"
                "- reload_type: u8 0x5e46 (0x464ba30; an attachment with u8 0xd91 turns 1 into 0): 0 magazine, 1 per round.\n"
                "  For 1, getweaponreloadtime (0x735cdf0) returns reload_start_ms (u16 0xc8, 0x4675260) + reload_ms (one\n"
                "  round) + reload_end_ms (u16 0xf8, 0x46738e0; 0x104 under a weapon-state bit); empty start for the per-round\n"
                "  reload: 0xac + u16 0xc4 or 0xc6 (not in the table).\n"
                "- raise_ms (u16 0x30a), raise_quick_ms (u16 0x328, 0x33a under player flag 0x1c10): the raise state's time\n"
                "  for weapon anims 0x11 and 0x3c (0x4593d40; first raise is 0x12). drop_ms (u16 0x308): the time of weapon\n"
                "  anim 0x10 (0x4594250), which the weapon stats UI (0x4cec52c) adds to the raise as the swap time. Each is\n"
                "  scaled by the player's perks in game (0x4649d40 raise, 0x4649ab0 drop), not here.\n"
                "- sprint_to_fire_ms = max(1, (int)(u16 0x522 x tunables 0x5a9c)), super_sprint_to_fire_ms the same\n"
                "  with u16 0x524 (0x45891e0, 0x461f8d0: a single-precision product truncated like the game: 250 x 0.76f is 190.0f).\n"
                "- ads_time_ms: 0x5dac (aiming in). ads_out_time_ms: 0x5db0 (aiming out). 0x462ee30 reads 4 times,\n"
                "  0x462ea90 turns the first two into rates, and 0x45876f0 uses the first while the aim is wanted (the ADS\n"
                "  fraction ps+0x560, playerads, rising), the second when released.\n"
                "- muzzle_velocity_mps: 0x30 (metres per second).\n"
                "- ballistic: u8 0x68 of the ballistic block (tunables +0x20; 0x48547d0): 1 the bullet flies (0x4041e40\n"
                "  moves it along the block's distance table and drops it), 0 for launchers and grenades. gravity_mps2 =\n"
                "  386 (the dvar 0x42ac8a4 registers, in/s2) x f32 0x40 (block +0x20) x 0.0254: 0x4041e40 lowers the\n"
                "  bullet by 0.5 x 386 x factor x t^2.\n"
                "- explosion_radius_m: getweaponexplosionradius (0x462c250): i32 0x794, or 0x7bc when u8 0x7f4 is set\n"
                "  (0x462c460); an attachment's block at 0x578 overrides it. Inches / 39.37 (the engine's distance unit,\n"
                "  as for the ranges). Empty when 0. Most weapons, bullet guns and fists included, hold 300 (7.62 m):\n"
                "  what the builtin returns, whether or not the weapon ever explodes (not decoded yet).\n"
                "- explosion_inner_damage / explosion_outer_damage: 0x4639d80 fills radii[3] and damages[3]; one ring:\n"
                "  radii 0 / 0x794 / 0x794, damages i32 0x7a0 (centre) / 0x7a4 / 0x7a4 (edge); with u8 0x7f4 three rings:\n"
                "  radii i32 0x7b4 / 0x7b8 / 0x7bc, damages 0x7c0 / 0x7c4 / 0x7c8. inner = damages[0], outer = damages[2]\n"
                "  (the stats UI 0x4cece30 shows them with radii[0] and radii[2]; 0x5040c10 hands radius[2] and both to\n"
                "  the explosion). Three-ring weapons only: explosion_inner_radius_m (radii[0]), explosion_mid_radius_m\n"
                "  (radii[1]) and explosion_mid_damage (damages[1]); explosion_radius_m is radii[2]. Written with the\n"
                "  radius (empty when 0). The falloff between rings is not traced.\n"
                "- damage_*: the first record of the table at 0x70 (0x46386d0): damage_max up to range_max_m, then the\n"
                "  first mid whose range is set and beyond the distance, else damage_min (0x464c9e0). Ranges are\n"
                "  inches / 39.37. Other tables (modes, profiles) are in the raw dump only.\n"
                "- hit_*: the multipliers of the table at 0x530 (0x4642180), by the game's hit location order.\n"
                "- penetration_level (weapon_def u8 0x1a40, 0x4648ad0) and penetration_depth_scale (weapon f32 0x488,\n"
                "  0x46489e0): see weapon_attachments.csv below.\n"
                "- sprint_speed_scale (0x5c14), super_sprint_speed_scale (0x5c28), prone_speed_scale (0x5c08): scales.\n"
                "- move_speed_scale (f32 0x5bf0) and ads_move_speed_scale (f32 0x5bfc): the standing move scales of the\n"
                "  speed functions (0x43a05e0, 0x43a28f0), the second while ps+0x1c bit 13 is set, which 0x43eaf50 sets\n"
                "  with the aim request (the bit that drives playerads). Crouched: 0x5c00 / 0x5c04 (raw dump).\n"
                "- sprint_mps = 190 x suit 0xe18 x sprint_speed_scale / 39.37, super_sprint_mps also x suit 0xe78 and\n"
                "  with super_sprint_speed_scale: the weapon stats UI's formula (0x4ced840). suit: the suit of the\n"
                "  gametype settings whose tag the set holds (empty when no settings name the set's tags, as for\n"
                "  'default'). *_mp_suit: the same with sat_defaultsuit_mp, the suit of the multiplayer settings (they\n"
                "  hold no tag, so the 'default' set is used unless a fallback settings bundle gives one).\n";
            L.AttachmentNotes =
                "\nweapon_attachments.csv: each weapon's default set with one attachment (every slot's list of\n"
                "weapon +0x80 + slot * 0x10, slot and index as 0x46843b0 reads them). weapon_loadouts.csv: the\n"
                "lines of loadouts.txt in this folder ('<weapon asset>: <attachment>, <attachment>...', an attachment by\n"
                "asset or display name), each loadout of the default set. How the attachments combine (the code):\n"
                "- Every getter gathers the attachments in the slot order 0, 5, 10, 11, 13, 16, 9, 8, 7, 6, 12, 4, 3, 2, 1, 14,\n"
                "  15 (0x4653b20 over the table 0xb43fe10; new exe 0x4683e70, 0xb4a4a70): 'the first attachment holding a\n"
                "  field' below is the first in that order (slot 0, Pack-a-Punch, before all others).\n"
                "- Alternate mode: slot 12's attachment (underbarrel launchers, dual fire, select fire) with u8 0xd91 = 0\n"
                "  counts only while the weapon's alternate mode is active (and its u8 0xd80 is set): then it comes first,\n"
                "  alone unless u8 0xd8b is set or its block 0x3d8 is null or holds u8 +0x3b. Its row in\n"
                "  weapon_attachments.csv (alt_mode 'active') is the weapon in that mode; 'never_active' (0xd80 = 0):\n"
                "  its fields never apply to these stats. weapon_loadouts.csv shows the weapon with the mode inactive.\n"
                "- clip_size = (int)(base x max(0, 1 + sum(attachment f32 0xb90 - 1))) (1 within 1e-6), base the i32 at 8\n"
                "  of the first attachment's block 0x400 that is >= 0, else tunables 0x5d48 (0x4637c90: the override is\n"
                "  scaled too; new exe 0x4667fe0). Perks (a class table under player perk bit 0xf) not applied.\n"
                "- max_ammo: the first attachment holding a block 0x400 decides (0x46690c0, new 0x4699410): u8 +0x2c set:\n"
                "  counted in magazines, i32 +0xc magazines when > 0 (else tunables 0x5d60); else i32 +0 replaces the max\n"
                "  ammo when >= 0. By magazines: clip_size x magazines (the clip getter it calls, 0x4756590, not traced); else (int)(max x max(0, 1 + sum(attachment f32\n"
                "  0xb8c - 1))). A mode dvar's extra magazines (0x466944a) not applied.\n"
                "- reload_ms, reload_empty_ms, the sprint-out times: the animation package of the override entry\n"
                "  (weapon_def 0x60) with the most condition groups whose groups all match (a group: any of its\n"
                "  conditions {slot, mask of slot indexes}; a group tied to a blueprint variant never matches here) and\n"
                "  whose time is not 0xffff, else the base package (0x46556b0, 0x464aab0, 0x46843b0). Reload modifiers\n"
                "  of perks and of 0x4757c60 are not applied.\n"
                "- sprint_to_fire_ms = max(1, (int)(time x 0x5a9c x (1 + sum(attachment 0x250->0x08 +0x18 - 1)) +\n"
                "  sum((int)(1000 x attachment 0x250->0x68 +4)))) (0x461f8d0); the same with the super sprint time.\n"
                "- ads_time_ms = max(1, ads_time / (1 + sum(0x250->0x18 +4 - 1)) + (int)(1000 x sum(0x250->0x90 +4)))\n"
                "  (0x462ee30, 0x46318c0); ads_time is replaced by (int)(1000 x t) of the first attachment with ADS\n"
                "  times at 0x458 (0x4652650; an optic's own at 0x550 and the 0x478 variant are not read).\n"
                "  ads_out_time_ms: the same with ads_out_time, 0x90 +8 and the override's second time.\n"
                "- reload_add_ms, reload_empty_add_ms: from the same animation package as the reload times.\n"
                "- Zombies Pack-a-Punch is an attachment of slot 0 (sat_zm_<gun>_pack, _pack4; sat_ob_<gun>_tier1..4 for\n"
                "  the other mode): its row in weapon_attachments.csv is the upgraded weapon (names only: no code link).\n"
                "- muzzle_velocity_mps = velocity x product(attachment 0x250->0xd0 +4) (0x46362d4).\n"
                "- fire_time_ms = (int)(t x max(0, 1 + sum(attachment 0x250->0xe0 +4 - 1))) (0x463a9b0, which weaponfiretime\n"
                "  and the stats UI call): t is the i32 0xbd8 of the first attachment holding one (0: none; not an attachment\n"
                "  with u8 0xd75 = 1, an alternate mode, unless active), else tunables 0x5cd4. rpm = 60000 / fire_time_ms.\n"
                "  Not applied: the alternate mode's times (tunables 0x5cf0, attachment 0xbdc), the fire-rate ramp of\n"
                "  tunables 0x5aa4 / 0x5d08 (attachment 0x9b8 / 0x9c0; the stats UI ramps over 0x5d4c shots) and the\n"
                "  player-state factors (aiming, perks, akimbo halving).\n"
                "- fire_delay_ms: the first attachment's block 0x5e8 gives it (+4), x the product of each attachment's\n"
                "  f32 the pointer 0x5f8 leads to (0x4679220). rechamber_ms: the first attachment's block 0x3d8 gives the\n"
                "  bolt action (u8 +0x35, 0x46932a0); the package as for the reload (the 0x398 +9 variant 0x4690b20 not\n"
                "  applied). charge_*: the first attachment holding a block 0x588 (0x46b1990) gives the kind (u8 +0xb8),\n"
                "  the time (f32 +0x90) and the waits (f32 +0xa0, +0x9c); the time x the product of the attachments' f32\n"
                "  0xd40 (1 within 1e-6). The fraction is the tunables' (0x46b26a0).\n"
                "- burst_delay_ms = floor(t x max(0, 1 + sum(attachment 0x250->0xe8 +4 - 1)) + 0.5) (0x4637000): t is the\n"
                "  i32 the first attachment's pointer 0x5e0 leads to (that attachment's own scale then left out), else\n"
                "  tunables 0x5a50. An attachment with u8 0xd75 = 1 overrides only while it is the weapon's active\n"
                "  alternate (0x46501b0): not here.\n"
                "- explosion_inner_damage / explosion_outer_damage: the first attachment with an explosion block (0x578)\n"
                "  gives the radius, the damages (+0xc / +0x10; three rings +0x20 radii, +0x2c / +0x34 damages) and the\n"
                "  ring flag (u8 +0x60, 0x462c460).\n"
                "- gravity_mps2: the first attachment's ballistic block (0x620) replaces the tunables' (0x4636140).\n"
                "- damage_* / range_*_m: the first record of mode 0 (the one the weapon stats UI 0x4cedec0 shows). The first\n"
                "  attachment with a damage table at 0x408 (laid out as the tunables' 0x70 table) replaces the weapon's\n"
                "  damages and ranges; then each attachment multiplies them: by its scale table 0x410 when it has one (per\n"
                "  record 10 f32: the 5 damage scales in the record's order, then the range scales of range_max, mid1, mid2,\n"
                "  mid3, and +0x24), else every damage by its modifier block 0x250->0xd8 +4 and every range by f32 0xb94\n"
                "  (0: none). A product within 1e-6 of 1 counts as 1; damages are truncated (0x46386d0, 0x464a150; the stats\n"
                "  UI calls 0x464cb80 with an outside scale of 1). Ranges in metres (inches / 39.37). A range of 0 is a\n"
                "  step not used.\n"
                "- hit_*: the first attachment with a table at 0x9d0 (22 f32, the hit location order) replaces the weapon's\n"
                "  (0x4642180).\n"
                "- penetration_level: weapon_def u8 0x1a40, or the u8 at +0 of the first attachment's block 0x368; plus the\n"
                "  attachments' i32 0xcbc (FMJ: 1), clamped to [1, 6] when both are non-zero (0x4648ad0). 0 does not\n"
                "  penetrate (0x46126b0 returns no depth). Weapons: shotguns 1, SMGs and pistols 2, rifles and DMRs 3, LMGs and\n"
                "  snipers 4, the hand cannon 5; 6 is a killstreak's, for which the stats UI shows no depth.\n"
                "- penetration_depth_scale: weapon f32 0x488, or the f32 at +4 of the first attachment's block 0x368\n"
                "  (0x46489e0); 0x46126b0 multiplies by it the depth a global table gives for the level and the surface\n"
                "  (not in the zones: the depth itself is not exported).\n"
                "- perks: the perks the attachments give, u32 script string hashes at 0x290 (count u8 0xd79) named by the\n"
                "  zones' strings (#<hash> otherwise): the builtins 0x752cc20 (returns them) and 0x752fdd0 (tests one)\n"
                "  read the list; e.g. specialty_armorpiercing (FMJ), specialty_incendiary (Dragon's Breath: the burning is\n"
                "  scripted, not a weapon field).\n";
            L.RulesNotes =
                "\nweapon_attachment_rules.csv: which attachments a weapon cannot hold together, from the attachments'\n"
                "own lists (no weapon or blueprint level list: a weapon only lists its attachments by slot). The weapon\n"
                "build (0x4614550, new exe 0x46448a0) calls 0x46143c0 (new 0x4644710) on every pair of its attachments,\n"
                "both ways: (A, B) is true when one of A's lists names B, and A is then dropped (0x461515f).\n"
                "- excludes, via 'group <id>': B's u32 0xb48 (a group shared by a family: barrels, magazines, lasers...)\n"
                "  is in A's u32 list 0x280 (count u8 0xd77). Named when a zone string hashes to it.\n"
                "- excludes, via 'attachment': B's u32 0xb30 (the low 32 bits of the script string hash of B's name) is\n"
                "  in A's inline u32 list 0x298 (count u8 0xd7a).\n"
                "- blocks_slot: A's u32 list 0x288 (count u8 0xd78) holds B's slot id: 0x4635ca0 returns the script\n"
                "  string of the slot (table 0xb4400d0, filled at start: gametype, receiver, frontpiece, backpiece,\n"
                "  magazine, override, muzzle, reargrip, trigger, extra, scope, scopealt, underbarrel, modifier,\n"
                "  conversionkit, dynamic, other for slots 0-16): A cannot be used with anything in that slot.\n"
                "- brings: A's inline list 0x120 (16 bytes each, the attachment id at 0; count u8 0x230) installs those\n"
                "  attachments in their slots (0x4612510 finds what brought a part; the build puts them in, replacing the\n"
                "  slot's pick). A part brought so (e.g. a drum magazine that comes with a conversion) may exclude the\n"
                "  default part of another slot: other_is_default marks it.\n"
                "- The Gunsmith UI asks the same test (0x8eb6340, a Lua builtin: true when an equipped attachment's lists\n"
                "  name the candidate).\n"
                "- weapon_attachments.csv: excludes (the weapon's attachments either list names), brings, slot_name (the\n"
                "  slot's script string), alt_mode. weapon_loadouts.csv: brought (installed by the picks), dropped (what\n"
                "  the build removes, in slot order), stats of what remains with the alternate mode inactive.\n"
                "- Not here: how many attachments a loadout may hold. The build walks all 17 slots with no count; the\n"
                "  Gunsmith asks the Lua function GetMaxAttachmentPipCount (0x8eb3af7), compiled with hashed names.\n";
            L.AnimNotes =
                "\nweapon_anims.csv: the anim table of each weapon's base animation package (weapon_def 0x350): the\n"
                "package's +0x10 block holds a bitset of anim ids, the count (i64 +0x250), the sorted u16 ids (+0x258) and\n"
                "the xanims of the same index (+0x268). 0x4689470(block, id) tests the id's bit, binary-searches the ids and\n"
                "returns the xanim: the id is the anim's role, one enum for every package (raise 0x518, drop 0x51e,\n"
                "reload 0x43a, reload_empty 0x43d, idle 0x3a4, ads_up 0x801, inspect 0x883...). xanim: its name (the hash\n"
                "packages'), else xanim_<hash>.\n";
            L.DefaultPartsNotes =
                "\nweapon_default_parts.csv: the parts a weapon is built with when no blueprint (variant) is chosen: one\n"
                "row per slot holding a default attachment, with that attachment's own models (the models to assemble).\n"
                "- slot, attachment: 0x4697c87 takes slot s's attachment from the weapon blueprint (+0x40 + 8 s) and,\n"
                "  with none, from the weapon itself (+0x3a0 + 8 s, s from 1): the default attachment. slot is s (the\n"
                "  slot of weapon_attachments.csv; the default is one of that slot's list).\n"
                "- world_model, view_model: 0x46356d0 (attachment, blueprint index, view) returns, for blueprint index 0\n"
                "  (none), the attachment's +0x270 (view) or +0x268 (world), xmodel name hashes; an index k > 0 takes the\n"
                "  k-th attachmentblueprint of the attachment's list (+0x30, count +0x38, used when byte +0x3c is set),\n"
                "  its +0x70 (view) or +0x78 (world). A blueprint is a cosmetic variant, never the default part. Empty: no\n"
                "  model (sights built in, fire modes, ammo). A model is named as it is exported: the name the install\n"
                "  index lists for its hash (most parts live in the transient zones mp_av_* (view) and mp_aw_* (world)),\n"
                "  else the hash packages', else the other model's name with _vm_ / _wm_ swapped when that hashes to it,\n"
                "  else xmodel_<hash> (no index built yet: GrayWolf disk-index <install> --game bo7). Not applied:\n"
                "  the +0x278 model 0x46356d0 returns under a condition of its own (0xa007ba0 and not 0xa010d50) when set.\n"
                "- attachment_id: the attachment's name hash; its other cells stay empty when no zone read holds it.\n";
            return L;
        }();
        return L;
    }

    // ---- the level (C2M's BlackOps7.cs and BlackOps6 structs, offsets from the gfx_map loader's
    // tables, 0x385b900 and its readers). gfx_map (0x10): the GfxWorld (0xb370) at 8, its name at 8.
    // GfxWorldSurfaces inline at 0xd8: surface count u32 0, material count u32 0xc, brush model
    // count u32 0x14; brush models 0x58 (60 bytes: first surface u32 48, end u32 52), surfaces 0x78
    // (40 bytes), materials 0xa0 (asset pointers), per-surface draw data 0xc0 (128 bytes).
    constexpr int64_t WorldName = 8, Surf = 0xd8;
    constexpr int64_t SurfCount = 0, SurfMaterialCount = 0xc, SurfBrushCount = 0x14, SurfBrushes = 0x58, SurfSurfaces = 0x78,
                      SurfMaterials = 0xa0, SurfData = 0xc0;
    constexpr int64_t BrushSize = 60, BrushStart = 48, BrushEnd = 52;
    // A surface (40): first index u32 4, packed index table u32 8 (in 32-byte tables), its draw data
    // u32 12, material u32 16, face count u16 20, packed table count u16 22, vertex count u16 24,
    // packed indices u32 36
    constexpr int64_t SurfaceSize = 40, SfFirstIndex = 4, SfTable = 8, SfData = 12, SfMaterial = 16, SfFaces = 20, SfTables = 22,
                      SfVertices = 24, SfPacked = 36;
    // Its draw data (128): position offset x y z and scale 0, its transient zone u32 16, uv layers
    // u32 28, byte offsets into the transient zone's position data: positions (u64: 21 bits per
    // axis) 40, tangent frames (u32) 44, colours 52 (0: none), uvs (2 floats per layer) 56
    constexpr int64_t DataSize = 128, DtZone = 16, DtLayers = 28, DtXyz = 40, DtTangent = 44, DtColor = 52, DtUv = 56;
    // gfx_map_trzone (0x190): its index i32 (Spec::TzIndex, 0x14); its draw data inline (Spec::TzDraw,
    // 0x18): position data size u32 0, index count u32 4, packed table count u32 8, packed indices
    // size u32 0x10, the position data 0x18, the u16 indices 0x20, the 32-byte packed tables 0x28,
    // the packed indices 0x30
    constexpr int64_t TzPosSize = 0, TzPos = 0x18, TzIndices = 0x20, TzTables = 0x28, TzPacked = 0x30;
    // GfxWorldStaticModels inline at 0x258: model count u32 4, instance count u32 8 (24-byte
    // records at 0xa0: first placement u32 0, count u16 4, model u16 8), placement count u32 0xc
    // (24 bytes at 0x128: origin 3 x i32 / 4096, rotation 4 x u16 over [-1, 1] x y z w, scale half
    // float 20), models 0x90 (16 bytes, the XModel at 0)
    constexpr int64_t SModels = 0x258, SmModelCount = 4, SmInstCount = 8, SmPlaceCount = 0xc, SmModels = 0x90, SmInsts = 0xa0,
                      SmPlacements = 0x128;
    // The baked light (BakedPages.h; proven on mp_sat_flushed, mp_sat_sm_onsen, mp_rex_m_library and
    // mp_rex_rm_shipment): a vertex's lightmap uv, 2 x u16 / 65535, its offset at 48 of the draw data (0: none); each
    // placement's box, u32 each, at 0xe8 of GfxWorldStaticModels; the transient zone's records: Spec::TzLightmap, TzBoxes
    constexpr int64_t DtLightmapUv = 48, SmLights = 0xe8;

    bool BO7Zone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
    {
        const int64_t Asset = Root("gfx_map");
        if (Asset < 0) return false;
        const int64_t World = Off(PointerAt(Asset + 8));
        if (World < 0) return false;
        const auto& Img = Image();
        FILE* Dbg = Maps::DebugFile();
        Scene.Name = StringAt(PointerAt(World + WorldName));
        if (Scene.Name.empty()) Scene.Name = Name();

        // ---- the transient zones' draw data, by their index: this zone's and its _tr zones'
        struct DrawData
        {
            const uint8_t* Pos = nullptr;
            uint64_t PosSize = 0;
            const uint8_t* Buf = nullptr;   // the zone holding the index data
            size_t BufSize = 0;
            uint64_t Indices = 0, Tables = 0, Packed = 0;   // offsets into Buf
            bool Ok = false;
        };
        std::unordered_map<int32_t, DrawData> Zones;
        std::vector<BakedPages::Records> LightZones;
        std::vector<uint64_t> ProbeZones;
        const auto AddZone = [&](uint64_t Tz, const uint8_t* Buf, size_t BufSize, uint64_t Base) {
            DrawData D;
            const uint64_t Draw = Tz + (uint64_t)Family.TzDraw;
            D.PosSize = Get<uint32_t>(Draw + TzPosSize);
            const uint64_t PosAt = Get<uint64_t>(Draw + TzPos), IdxAt = Get<uint64_t>(Draw + TzIndices);
            const uint64_t TabAt = Get<uint64_t>(Draw + TzTables), PackAt = Get<uint64_t>(Draw + TzPacked);
            D.Pos = Locate(PosAt, D.PosSize);
            D.Buf = Buf, D.BufSize = BufSize;
            D.Ok = D.Pos != nullptr && IdxAt >= Base && TabAt >= Base && PackAt >= Base && IdxAt - Base < BufSize && TabAt - Base < BufSize &&
                   PackAt - Base < BufSize;
            if (D.Ok) D.Indices = IdxAt - Base, D.Tables = TabAt - Base, D.Packed = PackAt - Base;
            const int32_t Index = Get<int32_t>(Tz + (uint64_t)Family.TzIndex);
            if (Family.TzLightmap > 0 && std::none_of(LightZones.begin(), LightZones.end(), [&](const auto& Z) { return Z.Zone == (uint32_t)Index; }))
                LightZones.push_back({ (uint32_t)Index, Get<uint64_t>(Tz + (uint64_t)Family.TzLightmap), Get<uint64_t>(Tz + (uint64_t)Family.TzBoxes) });
            if (Family.MapLook) ProbeZones.push_back(Get<uint64_t>(Tz + (uint64_t)IwProbes::Layout().Zone));
            const auto Have = Zones.find(Index);
            if (Have == Zones.end() || (!Have->second.Ok && D.Ok)) Zones[Index] = D;
        };
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "gfx_map_trzone")) AddZone(Live().Addr((uint64_t)I.Pos), Img.data(), Img.size(), Live().Origin());
        for (const auto& S : Beside.All())
            for (const auto& I : S->R.Instances)
                if (I.Owner < S->R.OwnerNames.size() && S->R.OwnerNames[I.Owner] == "gfx_map_trzone")
                    AddZone(S->Base + (uint64_t)I.Pos, S->Bytes.data(), S->Bytes.size(), S->Base);

        const int64_t W = World + Surf;
        const uint32_t SurfaceCount = At<uint32_t>(Img, W + SurfCount), BrushCount = At<uint32_t>(Img, W + SurfBrushCount);
        const uint32_t MaterialCount = At<uint32_t>(Img, W + SurfMaterialCount);
        const int64_t Surfaces = Off(PointerAt(W + SurfSurfaces)), Brushes = Off(PointerAt(W + SurfBrushes));
        const int64_t Data = Off(PointerAt(W + SurfData)), MaterialsAt = Off(PointerAt(W + SurfMaterials));
        if (Dbg)
            std::fprintf(Dbg, "[map] %s world %llx surfaces %u at %llx brushes %u at %llx data %llx materials %u at %llx trzones %zu (%zu zones beside)\n",
                         Scene.Name.c_str(), (long long)World, SurfaceCount, (long long)Surfaces, BrushCount, (long long)Brushes, (long long)Data,
                         MaterialCount, (long long)MaterialsAt, Zones.size(), Beside.All().size());
        if (Surfaces < 0 || Data < 0) return false;

        // a world vertex: its surface's first vertex key + its index in the surface
        std::vector<uint32_t> FirstKey(SurfaceCount + 1, 0);
        for (uint32_t S = 0; S < SurfaceCount; S++)
            FirstKey[S + 1] = FirstKey[S] + At<uint16_t>(Img, Surfaces + (int64_t)S * SurfaceSize + SfVertices);
        const Maps::WorldBuilder::Fetch Fetch = [&](uint32_t Key, Maps::Vertex& V) {
            const auto It = std::upper_bound(FirstKey.begin(), FirstKey.end(), Key);
            if (It == FirstKey.begin() || It == FirstKey.end()) return false;
            const uint32_t S = (uint32_t)(It - FirstKey.begin() - 1), I = Key - FirstKey[S];
            const int64_t Sf = Surfaces + (int64_t)S * SurfaceSize;
            const int64_t D = Data + (int64_t)At<uint32_t>(Img, Sf + SfData) * DataSize;
            const auto Z = Zones.find((int32_t)At<uint32_t>(Img, D + DtZone));
            if (Z == Zones.end() || !Z->second.Ok) return false;
            const uint8_t* Pos = Z->second.Pos;
            const uint64_t PosSize = Z->second.PosSize;
            const auto Read = [&](uint64_t At, void* Out, size_t N) {
                if (At + N > PosSize) return false;
                std::memcpy(Out, Pos + At, N);
                return true;
            };
            uint64_t P = 0;
            if (!Read(At<uint32_t>(Img, D + DtXyz) + (uint64_t)I * 8, &P, 8)) return false;
            const float Scale = At<float>(Img, D + 12);
            for (int K = 0; K < 3; K++) V.Pos[K] = (float)((P >> (21 * K)) & 0x1FFFFF) * Scale + At<float>(Img, D + K * 4);
            uint32_t Tan = 0;
            if (Read(At<uint32_t>(Img, D + DtTangent) + (uint64_t)I * 4, &Tan, 4))
            {
                float N[3];
                IwctxReaders::UnpackNormalQuat(Tan, N);
                V.Normal[0] = N[0], V.Normal[1] = N[1], V.Normal[2] = N[2];
            }
            const uint32_t Layers = std::max(At<uint32_t>(Img, D + DtLayers), 1u);
            Read(At<uint32_t>(Img, D + DtUv) + (uint64_t)I * 8 * Layers, V.Uv, 8);
            const uint32_t ColorAt = At<uint32_t>(Img, D + DtColor);
            if (ColorAt != 0) Read(ColorAt + (uint64_t)I * 4, V.Color, 4);
            return true;
        };
        // a blended surface's other UV sets: DtLayers pairs a vertex in a row, the first its Uv
        const Maps::WorldBuilder::FetchUvs MoreUvs = [&](uint32_t Key, float* Out, uint32_t Max) -> uint32_t {
            const auto It = std::upper_bound(FirstKey.begin(), FirstKey.end(), Key);
            if (It == FirstKey.begin() || It == FirstKey.end()) return 0;
            const uint32_t S = (uint32_t)(It - FirstKey.begin() - 1), I = Key - FirstKey[S];
            const int64_t D = Data + (int64_t)At<uint32_t>(Img, Surfaces + (int64_t)S * SurfaceSize + SfData) * DataSize;
            const auto Z = Zones.find((int32_t)At<uint32_t>(Img, D + DtZone));
            if (Z == Zones.end() || !Z->second.Ok) return 0;
            const uint32_t Layers = std::max(At<uint32_t>(Img, D + DtLayers), 1u);
            const uint64_t Uv = At<uint32_t>(Img, D + DtUv) + (uint64_t)I * 8 * Layers;
            const uint32_t N = std::min(Layers - 1, Max);
            for (uint32_t L = 0; L < N; L++)
                if (Uv + (L + 2) * 8 <= Z->second.PosSize) std::memcpy(Out + L * 2, Z->second.Pos + Uv + (L + 1) * 8, 8);
            return N;
        };
        // the zones' lightmap pages, and a vertex's uv in its zone's
        const BakedPages::Locate LightAt = [this](uint64_t A, uint64_t N) { return Locate(A, N); };
        const BakedPages::Counters LightCount = [this](const std::string& N) -> size_t& { return Counter(N); };
        std::map<uint32_t, int> Pages;
        BakedPages::AddLightmaps(Scene, *Family.Light, LightAt, LightZones, Pages, LightCount);
        const Maps::WorldBuilder::FetchLightmapUv LightmapUv = [&](uint32_t Key, float* Out) {
            const auto It = std::upper_bound(FirstKey.begin(), FirstKey.end(), Key);
            if (It == FirstKey.begin() || It == FirstKey.end()) return false;
            const uint32_t S = (uint32_t)(It - FirstKey.begin() - 1), I = Key - FirstKey[S];
            const int64_t D = Data + (int64_t)At<uint32_t>(Img, Surfaces + (int64_t)S * SurfaceSize + SfData) * DataSize;
            const auto Z = Zones.find((int32_t)At<uint32_t>(Img, D + DtZone));
            const uint64_t Uv = At<uint32_t>(Img, D + DtLightmapUv) + (uint64_t)I * 4;
            if (Z == Zones.end() || !Z->second.Ok || Uv + 4 > Z->second.PosSize) return false;
            uint16_t Packed[2];
            std::memcpy(Packed, Z->second.Pos + Uv, 4);
            for (int K = 0; K < 2; K++) Out[K] = (float)Packed[K] / 65535.0f;
            return true;
        };
        // a surface's material, nullopt when the game never draws it (caulk, a shadow caster): no surface then
        std::unordered_map<uint32_t, std::optional<std::string>> Materials;
        const auto MaterialOf = [&](uint32_t Index) -> const std::optional<std::string>& {
            auto Found = Materials.find(Index);
            if (Found == Materials.end())
            {
                const uint64_t Address = MaterialsAt >= 0 && Index < MaterialCount ? PointerAt(MaterialsAt + (int64_t)Index * 8) : 0;
                if (Dbg)
                    std::fprintf(Dbg, "[map material] %u at %llx (%s) hash %llx images %llx (%s) indices %llx\n", Index, (unsigned long long)Address,
                                 ZoneOf(Address).c_str(), (unsigned long long)Get<uint64_t>(Address), (unsigned long long)Get<uint64_t>(Address + Family.Material.Images),
                                 ZoneOf(Get<uint64_t>(Address + Family.Material.Images)).c_str(), (unsigned long long)Get<uint64_t>(Address + Family.Material.Slots));
                const XMaterial_t Mat = GameBlackOps7::ReadXMaterial(Address, Family.Material);
                if (Dbg)
                    for (const auto& I : Mat.Images)
                        std::fprintf(Dbg, "[map material]   %s semantic %x %s at %llx (%s)\n", Mat.MaterialName.c_str(), I.SemanticHash, I.ImageName.c_str(),
                                     (unsigned long long)I.ImagePtr, ZoneOf(I.ImagePtr).c_str());
                Found = Materials.emplace(Index, MaterialDrawn(Mat) ? std::optional<std::string>(Maps::AddMaterial(Scene, Mat)) : std::nullopt).first;
            }
            return Found->second;
        };
        const auto Range = [&](uint32_t B) {
            const int64_t Brush = Brushes + (int64_t)B * BrushSize;
            return std::make_pair(At<uint32_t>(Img, Brush + BrushStart), At<uint32_t>(Img, Brush + BrushEnd));
        };
        Maps::BuildWorld(Scene, Brushes >= 0 ? BrushCount : 0, SurfaceCount, Range, Fetch, [&](uint32_t S, Maps::WorldBuilder& Mesh) {
            const int64_t Sf = Surfaces + (int64_t)S * SurfaceSize;
            const int64_t D = Data + (int64_t)At<uint32_t>(Img, Sf + SfData) * DataSize;
            const auto Z = Zones.find((int32_t)At<uint32_t>(Img, D + DtZone));
            if (Z == Zones.end() || !Z->second.Ok)
            {
                Counter(Z == Zones.end() ? "map_surfaces_in_zones_not_read" : "map_surfaces_unread") += 1;
                return;
            }
            const DrawData& Dz = Z->second;
            const std::optional<std::string>& Material = MaterialOf(At<uint32_t>(Img, Sf + SfMaterial));
            const uint16_t Faces = At<uint16_t>(Img, Sf + SfFaces), Vertices = At<uint16_t>(Img, Sf + SfVertices);
            if (!Material)
            {
                Counter("map_triangles_not_drawn") += Faces;
                return;
            }
            const auto Page = Pages.find((uint32_t)Z->first);
            const int Lightmap = Page == Pages.end() || At<uint32_t>(Img, D + DtLightmapUv) == 0 ? -1 : Page->second;
            if (!Pages.empty()) Counter(Lightmap < 0 ? "map_surfaces_without_lightmap" : "map_lightmapped_surfaces") += 1;
            const uint32_t TableCount = At<uint16_t>(Img, Sf + SfTables);
            const uint64_t TableAt = Dz.Tables + (uint64_t)At<uint32_t>(Img, Sf + SfTable) * 32;
            const uint64_t PackedAt = Dz.Packed + At<uint32_t>(Img, Sf + SfPacked);
            const uint64_t IndexAt = Dz.Indices + (uint64_t)At<uint32_t>(Img, Sf + SfFirstIndex) * 2;
            for (uint32_t F = 0; F < Faces; F++)
            {
                uint32_t X[3]{};
                if (!MeshDecode::UnpackDeltaFace(Dz.Buf, Dz.BufSize, TableAt, TableCount, PackedAt, IndexAt, F, X, 32, MeshDecode::Edge::Partial) || X[0] >= Vertices ||
                    X[1] >= Vertices || X[2] >= Vertices)
                {
                    Counter("map_triangles_unread") += 1;
                    continue;
                }
                if (!Mesh.Triangle(*Material, FirstKey[S] + X[0], FirstKey[S] + X[1], FirstKey[S] + X[2], Lightmap)) Counter("map_triangles_unread") += 1;
            }
        }, MoreUvs, Pages.empty() ? Maps::WorldBuilder::FetchLightmapUv() : LightmapUv);

        // ---- the static models: an instance record names a model and a run of placements. A
        // model in this zone is read by ExportMap; one a transient zone defines is read here.
        const int64_t Sm = World + SModels;
        const uint32_t ModelCount = At<uint32_t>(Img, Sm + SmModelCount), InstCount = At<uint32_t>(Img, Sm + SmInstCount);
        const uint32_t PlaceCount = At<uint32_t>(Img, Sm + SmPlaceCount);
        const int64_t SModelsAt = Off(PointerAt(Sm + SmModels)), Insts = Off(PointerAt(Sm + SmInsts)), Places = Off(PointerAt(Sm + SmPlacements));
        std::unordered_map<uint64_t, std::string> Beside;   // a transient zone's model -> its name ("" unread)
        const auto NameOf = [&](uint64_t Address) -> std::string {
            if (Live().Contains(Address))
            {
                if (Dbg)
                    std::fprintf(Dbg, "[map model] %llx name ptr %llx '%s' -> %s\n", (unsigned long long)Address, (unsigned long long)Get<uint64_t>(Address + ModelName),
                                 CString(Get<uint64_t>(Address + ModelName)).c_str(), ModelAt(Address).c_str());
                return ModelAt(Address);
            }
            if (Locate(Address, 0xd8) == nullptr) return std::string();
            auto Found = Beside.find(Address);
            if (Found != Beside.end()) return Found->second;
            std::string N = CoDAssets::GameInstance->ReadNullTerminatedString(Get<uint64_t>(Address + ModelName));
            N = N.empty() ? GameBlackOps7::HashName("xmodel", Get<uint64_t>(Address)) : Strings::Replace(N, "::", "_");
            CoDModel_t Model;
            Model.AssetName = ExportNaming::SafeFileName(N);
            Model.AssetPointer = Address;
            ExportWriters::LiveModel Read;
            std::string Crash;
            size_t Hidden = 0;
            const bool Added = ExportWriters::ReadModel(Model, Read, Crash) == 0 &&
                               Maps::AddModel(Scene, N, Read, [this](const XMaterial_t& M) { return MaterialDrawn(M); }, &Hidden);
            if (Hidden) Counter("map_model_faces_not_drawn") += Hidden;
            Counter(Added ? "map_models_beside" : "map_models_beside_unread") += 1;
            Beside.emplace(Address, Added ? N : std::string());
            return Added ? N : std::string();
        };
        // the spline models: the records of kind 1 (u16 6), their placements one run
        const IwSplines::Reader Splines(Img, Sm, *Family.Splines, [this](int64_t Field) { return Off(PointerAt(Field)); });
        uint32_t FirstSplined = UINT32_MAX;
        for (uint32_t K = 0; Insts >= 0 && K < InstCount; K++)
            if (const int64_t Rec = Insts + (int64_t)K * 24; At<uint16_t>(Img, Rec + 6) == 1) FirstSplined = (std::min)(FirstSplined, At<uint32_t>(Img, Rec));
        size_t Placed = 0;
        for (uint32_t K = 0; SModelsAt >= 0 && Insts >= 0 && Places >= 0 && K < InstCount; K++)
        {
            const int64_t Rec = Insts + (int64_t)K * 24;
            const uint32_t FirstPlace = At<uint32_t>(Img, Rec), Count = At<uint16_t>(Img, Rec + 4);
            const uint16_t Model = At<uint16_t>(Img, Rec + 8);
            const bool Splined = At<uint16_t>(Img, Rec + 6) == 1;
            if (Model >= ModelCount) continue;
            const uint64_t Address = PointerAt(SModelsAt + (int64_t)Model * 16);
            const std::string ModelName = NameOf(Address);
            if (ModelName.empty())
            {
                if (Dbg)
                    std::fprintf(Dbg, "[map no model] instance %u model %u address %llx located %d\n", K, Model, (unsigned long long)Address,
                                 Locate(Address, 0xd8) != nullptr);
                Counter("map_placements_without_model") += Count;
                continue;
            }
            if (Live().Contains(Address)) Models.emplace(ModelName, Address);
            for (uint32_t J = FirstPlace; J < FirstPlace + Count && J < PlaceCount; J++)
            {
                const int64_t P = Places + (int64_t)J * 24;
                Maps::Instance In = Maps::PackedPlacement(Img, P, true);
                In.Name = "smodel_" + std::to_string(J);
                In.Model = ModelName;
                In.LightIndex = (int64_t)J;
                // (a spline model's number in the list of their instances counts from the first of them)
                if (Splined) Splines.Add(Scene, std::move(In), J - FirstSplined);
                else Scene.StaticInstances.push_back(std::move(In));
                Placed++;
            }
        }
        BakedPages::AddModelLight(Scene, *Family.Light, LightAt, LightZones, PlaceCount, PointerAt(Sm + SmPlacements), PointerAt(Sm + SmLights), true,
                                  Family.Title, LightCount);
        if (Dbg)
            std::fprintf(Dbg, "[map] static models %u instances %u placements %u placed %zu\n", ModelCount, InstCount, PlaceCount, Placed);

        // ---- the sun and the lamps: com_map's ComWorld (pointer 8; count u32 0x5c, array 0x60, 0x118-byte records;
        // proven on mp_sat_flushed): intensity 56, colour 64, direction 76, origin 100, radius 112, cosHalfFovOuter 140,
        // flags 184 (4: a lamp, else a sun), kind 185 (its low bits 2: a spot). Lights with no intensity are dummies. A
        // map whose com_map holds none has its sun in its lightstate (Modern Warfare 4)
        if (Family.TzLightmap > 0)
        {
            const int64_t Com = Root("com_map"), Lit = Com < 0 ? -1 : Off(PointerAt(Com + 8));
            const uint32_t Count = Lit < 0 ? 0 : At<uint32_t>(Img, Lit + 0x5c);
            const int64_t Lights = Lit < 0 ? -1 : Off(PointerAt(Lit + 0x60));
            for (uint32_t K = 0; Lights >= 0 && K < Count && Lights + (int64_t)(K + 1) * 0x118 <= (int64_t)Img.size(); K++)
            {
                const int64_t Rec = Lights + (int64_t)K * 0x118;
                Maps::Light Out;
                Out.Intensity = At<float>(Img, Rec + 56);
                if (!(Out.Intensity > 0)) continue;
                for (int J = 0; J < 3; J++)
                {
                    Out.Color[J] = At<float>(Img, Rec + 64 + J * 4);
                    Out.Dir[J] = At<float>(Img, Rec + 76 + J * 4);
                    Out.Origin[J] = At<float>(Img, Rec + 100 + J * 4);
                }
                const bool Spot = (Img[(size_t)(Rec + 185)] & 7) == 2;
                Out.Kind = !(Img[(size_t)(Rec + 184)] & 4) ? Maps::Light::Type::Sun : Spot ? Maps::Light::Type::Spot : Maps::Light::Type::Point;
                Out.Radius = At<float>(Img, Rec + 112);
                if (Spot) Out.CosHalfFovOuter = At<float>(Img, Rec + 140), Out.CosHalfFovInner = At<float>(Img, Rec + 144);
                Counter(Out.Kind == Maps::Light::Type::Sun ? "map_suns" : "map_lamps")++;
                Scene.Lights.push_back(Out);
            }
            if (const int64_t State = Root("lightstate"); State >= 0) BakedPages::AddLightStateSun(Scene, Img.data() + State);
            BakedPages::LiveLights(Scene, 1000.0f / Family.LightUnit);
            if (Family.MapLook)
            {
                BO7Look::Source Src;
                Src.Names = { Name(), Scene.Name };
                Src.World = Live().Addr((uint64_t)World), Src.ProbeZones = ProbeZones;
                Src.At = [this](uint64_t A, uint64_t N) { return Locate(A, N); };
                Src.Fetch = [Cache = CoDAssets::GamePackageCache](uint64_t Key, uint32_t& Size) {
                    return Cache ? Cache->ExtractPackageObject(Key, Size) : nullptr;
                };
                for (const auto& I : Walk().Instances)
                    if (I.Parent < 0 && I.Owner < Walk().OwnerNames.size() && BO7Look::Wanted(Walk().OwnerNames[I.Owner]))
                        Src.Assets.push_back({ Walk().OwnerNames[I.Owner], Live().Addr((uint64_t)I.Pos) });
                for (const auto& S : this->Beside.All())
                    for (const auto& I : S->R.Instances)
                        if (I.Parent < 0 && I.Owner < S->R.OwnerNames.size() && S->R.OwnerNames[I.Owner] == "gradingclut")
                            Src.Assets.push_back({ "gradingclut", S->Base + (uint64_t)I.Pos });
                if (Dbg)
                    for (const auto& M : Scene.Lightmaps) std::fprintf(Dbg, "[map] lightmap median %g\n", M.Median);
                BO7Look::Vision(Scene, Src, LightCount);
                BO7Look::Read(Scene, Src, LightCount);
            }
            // its vision set (a visionset asset: the text's length u32 8, the text 0x10); those seen name no range
            else if (const int64_t Vs = Root("visionset"); Vs >= 0)
                if (const uint8_t* Text = Locate(PointerAt(Vs + 0x10), At<uint32_t>(Img, Vs + 8)))
                {
                    Scene.Vision.Name = Scene.Name;
                    IwVision::Parse(std::string((const char*)Text, At<uint32_t>(Img, Vs + 8)), Scene.Vision);
                }
            if (!IwVision::Look(Scene, LightCount)) BakedPages::StandInExposure(Scene, Family.LightUnit, LightCount);
        }

        // ---- the terrain: vhmdata's heightmap, drawn where stterrain says (Games/IW/IwTerrain.h)
        if (const int64_t Vhm = Family.Terrain != nullptr ? Root("vhmdata") : -1; Vhm >= 0)
        {
            const int64_t St = Root("stterrain");
            IwTerrain::Source Src;
            Src.Locate = [this](uint64_t A, uint64_t N) { return Locate(A, N); };
            Src.ImageName = [this](uint64_t Field) {
                if (Field == 0) return std::string();
                return GameBlackOps7::HashName("ximage", Locate(Field, 8) != nullptr ? Get<uint64_t>(Field) : Field);
            };
            if (const int64_t Vtm = Root("vtmdata"); Vtm >= 0) Src.Vtm = Live().Addr((uint64_t)Vtm);
            Src.LayerMaterial = [this, &Scene](uint64_t Field) {
                return Locate(Field, (uint64_t)Family.Material.Size) != nullptr ? Maps::AddMaterial(Scene, GameBlackOps7::ReadXMaterial(Field, Family.Material))
                                                                                 : std::string();
            };
            std::map<std::string, size_t> Read;
            IwTerrain::Read(Scene, Src, Live().Addr((uint64_t)Vhm), St >= 0 ? Live().Addr((uint64_t)St) : 0, *Family.Terrain, IwTerrain::Options(), Read);
            for (const auto& [K, N] : Read) Counter("map_" + K) += N;
        }

        // ---- the scriptables: map_ents' instances (count u32 0x318, 0x60 records at 0x388: definition
        // 0, origin 8, angles 20); a definition (scriptable) lists every model of every state (count
        // 0xb4, pointers 0xb8; the Spec's offsets) and its parts (u8 0x64, 0x70 records at 0x30), each
        // with states (u32 0x30, 0x30 records at 0x38: name FNV-1a 0, events u32 0x10, 0x18 records
        // at 0x18: type u16 0xc, data 0x10). Event 7 sets the model: kind u8 0 (1 xmodel, 2 composite
        // by pointer or hash), asset 8. A composite (name 8, u16 0x34 parts of 0x40 at 0x10: origin 8,
        // quaternion 0x14, parent i32 0x30, xmodel 0x38) is a building level (MW4's DMZ FOB). A part
        // whose states differ is written as groups scriptable_<K>/<state>, one shown (doc/maps.md).
        if (const int64_t Ents = Root("map_ents"); Ents >= 0)
        {
            const uint32_t Count = At<uint32_t>(Img, Ents + Family.ScriptableCount);
            const uint64_t Records = PointerAt(Ents + Family.ScriptableRecords);
            size_t Dynamic = 0;
            std::map<uint64_t, uint64_t> CompositeAt;   // a composite by its hash (63 bits)
            for (const int64_t P : AllOf("xcompositemodel")) CompositeAt[At<uint64_t>(Img, P) & 0x7FFFFFFFFFFFFFFFull] = Live().Addr((uint64_t)P);
            // a state's name from its hash: the levels' names ("level_<n>", "level_<n>_blackcell"), else ""
            std::map<uint64_t, std::string> StateNames;
            for (int N = 0; N < 64; N++)
                for (const std::string& S : { "level_" + std::to_string(N), "level_" + std::to_string(N) + "_blackcell" })
                    StateNames.emplace(ExportNaming::Fnv1a(S), S);
            struct Placed
            {
                uint64_t Address = 0;
                float Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
                float Origin[3] = { 0, 0, 0 };
            };
            struct State
            {
                std::string Name, Composite;   // its name ("" unknown), the composite it sets ("" none)
                std::vector<Placed> Parts;
            };
            // a composite's parts in its own space, each composed with its parents' (none: -1)
            const auto CompositeParts = [&](uint64_t C, std::vector<Placed>& Out) {
                const uint32_t N = Get<uint16_t>(C + 0x34);
                const uint64_t List = Get<uint64_t>(C + 0x10);
                if (N == 0 || Locate(List, (uint64_t)N * 0x40) == nullptr) return;
                std::vector<Placed> Local(N);
                std::vector<int32_t> Parent(N);
                for (uint32_t I = 0; I < N; I++)
                {
                    const uint64_t R = List + I * 0x40ull;
                    float Q[4];
                    for (int A = 0; A < 3; A++) Local[I].Origin[A] = Get<float>(R + 8 + A * 4);
                    for (int A = 0; A < 4; A++) Q[A] = Get<float>(R + 0x14 + A * 4);
                    Maps::AxisFromQuat(Q, Local[I].Axis);
                    Local[I].Address = Get<uint64_t>(R + 0x38);
                    Parent[I] = Get<int32_t>(R + 0x30);
                }
                for (uint32_t I = 0; I < N; I++)
                {
                    Placed P = Local[I];
                    int Guard = 0;
                    for (int32_t Up = Parent[I]; Up >= 0 && Up < (int32_t)N && Guard < 64; Up = Parent[Up], Guard++)
                        Maps::Compose(Local[Up].Axis, Local[Up].Origin, P.Axis, P.Origin, P.Axis, P.Origin);
                    Counter("map_composite_parts_parented") += Guard > 0;
                    Out.push_back(P);
                }
            };
            // the model a state's first model event sets
            const auto ReadState = [&](uint64_t St, State& S) {
                if (const auto It = StateNames.find(Get<uint64_t>(St)); It != StateNames.end()) S.Name = It->second;
                const uint32_t Events = Get<uint32_t>(St + 0x10);
                const uint64_t List = Get<uint64_t>(St + 0x18);
                for (uint32_t E = 0; E < Events && Locate(List + E * 0x18ull, 0x18) != nullptr; E++)
                {
                    const uint64_t Ev = List + E * 0x18ull, Data = Get<uint64_t>(Ev + 0x10);
                    if (Get<uint16_t>(Ev + 0xc) != 7 || Locate(Data, 0x10) == nullptr) continue;
                    const uint8_t Kind = Get<uint8_t>(Data);
                    uint64_t Asset = Get<uint64_t>(Data + 8);
                    if (Kind == 1 && Locate(Asset, 0xd8) != nullptr) S.Parts.push_back({ Asset });
                    if (Kind == 2)
                    {
                        if (Locate(Asset, 0x38) == nullptr)
                        {
                            const auto It = CompositeAt.find(Asset & 0x7FFFFFFFFFFFFFFFull);
                            Asset = It != CompositeAt.end() ? It->second : 0;
                        }
                        if (Asset == 0 || Locate(Asset, 0x38) == nullptr) Counter("map_composites_unresolved")++;
                        else
                        {
                            S.Composite = CString(Get<uint64_t>(Asset + 8));
                            if (S.Composite.empty()) S.Composite = GameBlackOps7::HashName("xcompositemodel", Get<uint64_t>(Asset));
                            CompositeParts(Asset, S.Parts);
                        }
                    }
                    return;
                }
            };
            // what a state shows, to compare states
            const auto Shows = [](const State& S) {
                std::string Key = S.Composite;
                for (const Placed& P : S.Parts) Key += std::to_string(P.Address) + ",";
                return Key;
            };
            // not Blackcell's (the paid skin): its level's look
            const auto Regular = [](const State& S) {
                const auto Ends = [](const std::string& N, const std::string& E) { return N.size() >= E.size() && N.compare(N.size() - E.size(), E.size(), E) == 0; };
                return S.Name.find("blackcell") == std::string::npos && S.Composite.find("blackcell") == std::string::npos && !Ends(S.Composite, "_bc");
            };
            for (uint32_t K = 0; K < Count && Locate(Records + (uint64_t)K * 0x60, 0x60) != nullptr; K++)
            {
                const uint64_t Rec = Records + (uint64_t)K * 0x60, Def = Get<uint64_t>(Rec);
                if (Locate(Def, Family.ScriptableSize) == nullptr)
                {
                    Counter("map_scriptables_without_definition")++;
                    continue;
                }
                float Angles[3];
                Maps::Instance In;
                for (int A = 0; A < 3; A++) In.Origin[A] = Get<float>(Rec + 8 + A * 4), Angles[A] = Get<float>(Rec + 20 + A * 4);
                Maps::AnglesToAxis(Angles, In.Axis);
                const uint32_t ModelsIn = Get<uint32_t>(Def + Family.ScriptableModelCount);
                const uint64_t List = Get<uint64_t>(Def + Family.ScriptableModels);
                if (Dbg) std::fprintf(Dbg, "[map scriptable] %u models %u definition %llx\n", K, ModelsIn, (unsigned long long)Def);
                const std::string Base = "scriptable_" + std::to_string(K);

                // the parts whose states differ (or set a composite): their states
                std::vector<std::vector<State>> Staged;
                const uint32_t PartCount = Get<uint8_t>(Def + 0x64);
                const uint64_t Parts = Get<uint64_t>(Def + 0x30);
                for (uint32_t P = 0; P < PartCount && Locate(Parts + P * 0x70ull, 0x70) != nullptr; P++)
                {
                    const uint32_t N = Get<uint32_t>(Parts + P * 0x70ull + 0x30);
                    const uint64_t States = Get<uint64_t>(Parts + P * 0x70ull + 0x38);
                    std::vector<State> Read;
                    bool Composite = false;
                    std::set<std::string> Looks;
                    for (uint32_t S = 0; S < N && Locate(States + S * 0x30ull, 0x30) != nullptr; S++)
                    {
                        State St;
                        ReadState(States + S * 0x30ull, St);
                        if (St.Name.empty()) St.Name = !St.Composite.empty() ? St.Composite : "state_" + std::to_string(S);
                        Composite = Composite || !St.Composite.empty();
                        if (!St.Parts.empty()) Looks.insert(Shows(St));
                        Read.push_back(std::move(St));
                    }
                    if (Composite || Looks.size() > 1) Staged.push_back(std::move(Read));
                }

                // the models placed at the scriptable's origin: the definition's, less those its states place
                std::set<uint64_t> ByState;
                for (const auto& States : Staged)
                    for (const State& S : States)
                        for (const Placed& P : S.Parts) ByState.insert(P.Address);
                std::vector<uint64_t> Flat;
                for (uint32_t M = 0; M < ModelsIn && Locate(List + M * 8ull, 8) != nullptr; M++)
                    if (const uint64_t A = Get<uint64_t>(List + M * 8ull); !ByState.count(A)) Flat.push_back(A);

                // a group for the scriptable when it has states
                int Group = -1;
                if (!Staged.empty())
                {
                    Maps::Group G;
                    G.Name = Base, G.Kind = "scriptable";
                    std::copy(In.Axis, In.Axis + 9, G.Axis);
                    std::copy(In.Origin, In.Origin + 3, G.Origin);
                    Group = (int)Scene.Groups.size();
                    Scene.Groups.push_back(G);
                    Counter("map_scriptables_with_states")++;
                }
                const auto Place = [&](uint64_t Address, const Maps::Instance& At, const std::string& Name, int Under) {
                    const std::string Model = NameOf(Address);
                    if (Model.empty())
                    {
                        Counter("map_scriptable_models_unread")++;
                        return false;
                    }
                    if (Live().Contains(Address)) Models.emplace(Model, Address);
                    Maps::Instance I = At;
                    I.Name = Name, I.Model = Model, I.Group = Under;
                    Scene.DynamicInstances.push_back(I);
                    Dynamic++;
                    return true;
                };
                for (size_t M = 0; M < Flat.size(); M++) Place(Flat[M], In, Base + (M ? "_" + std::to_string(M) : std::string()), Group);

                for (size_t P = 0; P < Staged.size(); P++)
                {
                    const auto& States = Staged[P];
                    // the state shown: levels, the last regular one with a model (else the last with
                    // one); other states, the first with a model (a prop before it breaks)
                    int Shown = -1;
                    const bool Levels = std::any_of(States.begin(), States.end(), [](const State& S) { return S.Name.rfind("level_", 0) == 0; });
                    for (int S = 0; S < (int)States.size(); S++)
                        if (!States[S].Parts.empty() && (Levels ? Regular(States[S]) || Shown < 0 || !Regular(States[Shown]) : Shown < 0)) Shown = S;
                    std::set<std::string> Names;
                    for (int S = 0; S < (int)States.size(); S++)
                    {
                        const State& St = States[S];
                        if (St.Parts.empty()) continue;
                        Maps::Group G;
                        G.Name = (Staged.size() > 1 ? "part" + std::to_string(P) + "_" : std::string()) + St.Name;
                        if (!Names.insert(G.Name).second) G.Name += "_" + std::to_string(S);
                        G.Parent = Group, G.Kind = "state", G.Hidden = S != Shown;
                        std::copy(In.Axis, In.Axis + 9, G.Axis);
                        std::copy(In.Origin, In.Origin + 3, G.Origin);
                        const int Under = (int)Scene.Groups.size();
                        Scene.Groups.push_back(G);
                        Counter("map_scriptable_states")++;
                        Counter("map_scriptable_states_hidden") += G.Hidden;
                        size_t Written = 0;
                        for (size_t I = 0; I < St.Parts.size(); I++)
                        {
                            Maps::Instance At;
                            Maps::Compose(In.Axis, In.Origin, St.Parts[I].Axis, St.Parts[I].Origin, At.Axis, At.Origin);
                            Written += Place(St.Parts[I].Address, At, Base + "_" + std::to_string(S) + "_" + std::to_string(I), Under);
                        }
                        Counter("map_scriptable_state_parts") += Written;
                        if (!St.Composite.empty()) Counter("map_composite_parts") += Written;
                        if (Dbg)
                            std::fprintf(Dbg, "[map scriptable] %u state %d '%s' composite '%s' parts %zu%s\n", K, S, G.Name.c_str(), St.Composite.c_str(), Written,
                                         G.Hidden ? " hidden" : " shown");
                    }
                }
            }
            Counter("map_scriptables") += Count;
            Counter("map_scriptable_instances") += Dynamic;
        }

        IwSky::OfZone(Scene, 31, 58, IwSky::Texels, [&](const auto& Take) {
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "material") && Take(GameBlackOps7::ReadXMaterial(Live().Origin() + I.Pos, Family.Material))) return;
        });   // (Modern Warfare 4's the same places)

        // ---- the entities (EntityStrings), then the spawn points: where a Radiant map or a usermap
        // puts the player (the scriptable instances are drawn above)
        std::vector<IwctxReaders::MapEntity> Ents;
        EntityStrings(Ents);
        const size_t Strings = Ents.size();
        SpawnPoints(Ents, true);
        Scene.MapEnts += IwctxReaders::EntityText(Ents);
        Counter("map_ents") += Strings;
        Counter("map_spawn_points") += Ents.size() - Strings;

        // ---- the collision: Havok shapes (Games/Common/HavokTagfile.h). col_map's shape list gives
        // the shape tags' content flags; each collisiontile's mesh (the terrain and world) and
        // compound (the clip volumes, boxes and convex pieces) are placed in the world already
        if (const int64_t Clip = Root("col_map"); Clip >= 0 && Family.ClipShapeList >= 0)
        {
            Havok::LevelSource Src;
            Src.Locate = [this](uint64_t A, uint64_t N) { return Locate(A, N); };
            Src.ClipMap = Live().Addr((uint64_t)Clip);
            Src.ShapeList = Family.ClipShapeList, Src.ShapeListSize = Family.ClipShapeListSize;
            Src.TileShapes.assign(Family.TileShapes.begin(), Family.TileShapes.end());
            // the tiles: this zone's, and its transient zones' (Black Ops 7 keeps them there)
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "collisiontile")) Src.Tiles.push_back(Live().Addr((uint64_t)I.Pos));
            for (const auto& S : this->Beside.All())
                for (const auto& I : S->R.Instances)
                    if (I.Owner < S->R.OwnerNames.size() && S->R.OwnerNames[I.Owner] == "collisiontile") Src.Tiles.push_back(S->Base + (uint64_t)I.Pos);
            std::map<std::string, size_t> Read;
            Havok::ReadLevel(Scene.Collision, Src, 32.0f, Read);
            for (const auto& [K, N] : Read) Counter("map_" + K) += N;
        }
        return true;
    }

    void BO7Zone::EntityStrings(std::vector<IwctxReaders::MapEntity>& Out) const
    {
        // map_game_objects' pairs (its 0x60 struct at 0x10), then each script brush model's (at
        // 0x10); keys by IwEntityKeys' SaltFirst (the parser 0x78bb741)
        // a pair: type bits 28-31 (0 a string, 4 a vector, 10 starts an entity: its ordinal the
        // value), key bits 21-27, value bits 0-20 (mp_sat_sm_liminal's string pool is past 0xffff)
        constexpr IwctxReaders::PairPacking EntityPairs{ 21, 21, 10, 4 };
        const auto& Img = Image();
        const auto OffOf = [this](uint64_t A) { return Off(A); };
        const auto PtrAt = [this](int64_t P) { return PointerAt(P); };
        if (const int64_t Go = Root("map_game_objects"); Go >= 0)
            if (const int64_t P = Off(PointerAt(Go + 0x10)); P >= 0)
                IwctxReaders::EntityPairs(Img, P, OffOf, PtrAt, Out, IwEntityKeys::Scheme::SaltFirst, EntityPairs);
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "scriptbrushmodel"))
                IwctxReaders::EntityPairs(Img, I.Pos + 0x10, OffOf, PtrAt, Out, IwEntityKeys::Scheme::SaltFirst, EntityPairs);
    }

    void BO7Zone::SpawnPoints(std::vector<IwctxReaders::MapEntity>& Out, bool AlsoBeside) const
    {
        // the spawn classes by name: the rebuilt string cipher misses some of the zones' texts
        // (MW4's mp_spawn_point, 359 of mp_rex_transit's 387 spawn points), so a record would keep
        // its class as a hash a Radiant map or a usermap does not take for a spawn point. Each name
        // is registered by its own hash: only a class with exactly that hash gets it
        static const bool Registered = [] {
            std::vector<std::string> Names = { "info_player_start", "mp_spawn_point", "mp_global_intermission" };
            for (const char* Mode : { "", "tdm_", "dm_", "dom_", "sd_", "sr_", "koth_", "hq_", "ctf_", "war_", "gun_", "conf_", "grind_", "arena_",
                                      "infect_", "ball_", "blitz_", "siege_", "control_", "dd_", "xfire_", "robj_", "cyber_", "brm_", "br_", "gw_",
                                      "arm_", "hc_", "vip_", "bounty_", "ffa_", "sab_", "dem_", "snipe_", "jugg_", "payload_", "escort_", "kc_",
                                      "oic_", "risk_", "plunder_", "dmz_", "exfil_", "1v1_", "2v2_", "gunfight_" })
                for (const char* Role : { "spawn", "spawn_start", "spawn_allies", "spawn_axis", "spawn_allies_start", "spawn_axis_start",
                                          "spawn_secondary", "spawn_attacker", "spawn_defender", "spawn_attacker_start", "spawn_defender_start",
                                          "spawn_attacker_secondary", "spawn_defender_secondary", "spawn_attacker_a", "spawn_attacker_b",
                                          "spawn_defender_a", "spawn_defender_b", "spawn_team_three", "spawn_team_three_start", "spawn_point" })
                    Names.push_back(std::string("mp_") + Mode + Role);
            IwctxReaders::RegisterScriptStrings(Names);
            return true;
        }();
        (void)Registered;
        const auto Str = [](uint32_t H) {
            const std::string S = IwctxReaders::ScriptString32(H);
            return !S.empty() ? S : std::format("#{:08x}", H);
        };
        const auto Vec = [&](uint64_t A) { return std::format("{} {} {}", Get<float>(A), Get<float>(A + 4), Get<float>(A + 8)); };
        // a list: 0x48-byte records {classname u32 4, origin 0x10, angles 0x1c, its pairs: count u32
        // 0x34, 16-byte records at 0x40 {key (IwEntityKeys) 0, u32 value 8}}, read by address (this
        // zone's or a zone's served beside it)
        const auto Read = [&](uint32_t Spawns, uint64_t SpawnsAt) {
            for (uint32_t K = 0; SpawnsAt != 0 && K < Spawns && Locate(SpawnsAt + (uint64_t)K * 0x48, 0x48) != nullptr; K++)
            {
                const uint64_t R = SpawnsAt + (uint64_t)K * 0x48;
                IwctxReaders::MapEntity E;
                E.emplace_back("classname", Str(Get<uint32_t>(R + 4)));
                E.emplace_back("origin", Vec(R + 0x10));
                E.emplace_back("angles", Vec(R + 0x1c));
                const uint32_t N = Get<uint32_t>(R + 0x34);
                const uint64_t Pairs = Get<uint64_t>(R + 0x40);
                for (uint32_t J = 0; Pairs != 0 && J < N && J < 256 && Locate(Pairs + (uint64_t)J * 16, 16) != nullptr; J++)
                {
                    const std::string Key = IwEntityKeys::Name(Get<uint64_t>(Pairs + J * 16), IwEntityKeys::Scheme::SaltFirst);
                    if (Key != "classname") E.emplace_back(Key, Str(Get<uint32_t>(Pairs + J * 16 + 8)));
                }
                Out.push_back(std::move(E));
            }
        };
        // map_ents: count u32 Family.SpawnCount, the records at Family.Spawns
        if (const int64_t Ents = Root("map_ents"); Ents >= 0 && Family.SpawnCount >= 0)
            Read(Get<uint32_t>(Live().Addr((uint64_t)(Ents + Family.SpawnCount))), Get<uint64_t>(Live().Addr((uint64_t)(Ents + Family.Spawns))));
        // or (Family.SpawnPoints) each map_spawn_points asset: u16 count, the records 8 bytes on
        if (Family.SpawnPoints < 0) return;
        const auto List = [&](uint64_t Asset) { Read(Get<uint16_t>(Asset + Family.SpawnPoints), Get<uint64_t>(Asset + Family.SpawnPoints + 8)); };
        for (const auto& I : Walk().Instances)
            if (I.Parent < 0 && OwnerIs(I, "map_spawn_points")) List(Live().Addr((uint64_t)I.Pos));
        if (!AlsoBeside) return;
        for (const auto& S : Beside.All())
            for (const auto& I : S->R.Instances)
                if (!S->Before && I.Parent < 0 && I.Owner < S->R.OwnerNames.size() && S->R.OwnerNames[I.Owner] == "map_spawn_points")
                    List(S->Base + (uint64_t)I.Pos);
    }

    void BO7Zone::MapEntities(std::vector<IwctxReaders::MapEntity>& Out) const
    {
        // (a map's _subset_ai zone holds its map_spawn_points, no map_ents)
        const int64_t Ents = Root("map_ents");
        if (Ents < 0 && Family.SpawnPoints < 0) return;
        const auto& Img = Image();
        // a script string the records keep by the low 32 bits of its hash: its text when a zone
        // registered it, else "#<hex>"
        const auto Str = [](uint32_t H) {
            const std::string S = IwctxReaders::ScriptString32(H);
            return !S.empty() ? S : std::format("#{:08x}", H);
        };
        SpawnPoints(Out, false);
        if (Ents < 0) return;
        const auto Vec = [&](int64_t P) { return std::format("{} {} {}", At<float>(Img, P), At<float>(Img, P + 4), At<float>(Img, P + 8)); };
        // the scriptable instances: count u32 0x318, 0x60-byte records at 0x388 {its scriptable 0,
        // origin 8, angles 0x14 (pitch, yaw, roll), u64 0x20 and 0x28 (one of their own each), u32
        // script strings: classname 0x30, target 0x34, targetname 0x38, script_noteworthy 0x44, one
        // more at 0x48 ("1" to "6"); u32 0x4c to 0x54}. The keys: the values the scripts look these
        // entities up by (getentitylessscriptablearray(value, #key): 1 010 matches over the 7 zm maps,
        // each in its field only); zm_sat_hornet's 11 lanterns linked by target. A field not named
        // yet written by its offset when not 0
        const uint32_t Count = At<uint32_t>(Img, Ents + Family.ScriptableCount);
        const int64_t Records = Off(PointerAt(Ents + Family.ScriptableRecords));
        for (uint32_t K = 0; Records >= 0 && K < Count && Records + (int64_t)(K + 1) * 0x60 <= (int64_t)Img.size(); K++)
        {
            const int64_t R = Records + (int64_t)K * 0x60;
            IwctxReaders::MapEntity E;
            const auto Named = [&](const char* Key, int64_t At_) {
                if (const uint32_t V = At<uint32_t>(Img, R + At_); V != 0) E.emplace_back(Key, Str(V));
            };
            Named("classname", 0x30);
            Named("targetname", 0x38);
            Named("target", 0x34);
            Named("script_noteworthy", 0x44);
            E.emplace_back("origin", Vec(R + 8));
            E.emplace_back("angles", Vec(R + 0x14));
            const int64_t Def = Off(PointerAt(R));
            E.emplace_back("scriptable", Def >= 0 ? GameBlackOps7::HashName("scriptable", At<uint64_t>(Img, Def)) : std::string());
            for (const int64_t F : { 0x20, 0x28 })
                if (const uint64_t V = At<uint64_t>(Img, R + F); V != 0) E.emplace_back(std::format("0x{:02x}", F), std::format("{:016x}", V));
            Named("0x48", 0x48);
            for (const int64_t F : { 0x3c, 0x40, 0x4c, 0x50, 0x54, 0x58, 0x5c })
                if (const uint32_t V = At<uint32_t>(Img, R + F); V != 0) E.emplace_back(std::format("0x{:02x}", F), std::format("0x{:08x}", V));
            Out.push_back(std::move(E));
        }
    }

    std::vector<std::pair<std::string, std::vector<std::string>>> BO7Zone::CharacterHeads()
    {
        std::vector<IwctxAnimOwners::Served> All{ { Name(), Image(), Live().Origin(), &Walk() } };
        // the zones served beside, their script strings registered (a character's names)
        std::string Error;
        const auto* Tables = ExportWriters::ZoneProfile(Profile(), Error);
        for (const auto& S : Beside.All())
        {
            All.push_back({ S->Name, S->Bytes, S->Base, &S->R });
            if (Tables != nullptr) IwctxReaders::RegisterScriptStrings(IwctxReaders::ZoneStrings(S->Bytes, Tables->Profile.Dir));
        }
        // (the characters alone: the anim sets' walk is the anim owners')
        return IwctxAnimOwners::BodyHeads(IwctxAnimOwners::Zones(std::move(All), AnimOwnerLayout(Family)).Facts(false));
    }

    // The bodies' heads as the operator skins of other zones say: the zones the install index says
    // dress each body (SkinBodyPart, by its hash), opened whole (this zone parked meanwhile) and
    // their skins read once per process while the file is unchanged; a head named by the index's
    // names, else xmodel_<hash> (ModelBeside takes either)
    std::vector<std::pair<std::string, std::vector<std::string>>> BO7Zone::CharacterHeadsElsewhere(const std::vector<std::string>& Bodies)
    {
        std::vector<std::pair<std::string, std::vector<std::string>>> Out;
        if (Family.SkinType == nullptr || Owner == nullptr || Install.empty() || Bodies.empty()) return Out;
        std::string Error;
        Park();
        const auto Index = DiskGame::ZoneIndex::For(*Owner, Options, Install, IndexKey(), nullptr, nullptr, Error);
        Resume();
        if (!Index) return Out;
        std::map<size_t, std::vector<std::string>> Dress;   // index zone -> the bodies its skins dress
        for (const auto& B : Bodies)
            for (const size_t Z : Index->PartIn(SkinBodyPart, GameBlackOps7::HashIWAsset(B))) Dress[Z].push_back(B);
        struct Kept
        {
            uintmax_t Size = 0;
            fs::file_time_type When;
            std::vector<std::pair<uint64_t, uint64_t>> Pairs;
        };
        static std::mutex Lock;
        static std::map<std::string, Kept> Read;
        std::vector<std::pair<uint64_t, uint64_t>> Pairs;
        bool Parked = false;
        for (const auto& [Z, Dressed] : Dress)
        {
            std::vector<std::string> Found;
            std::string Why;
            if (!Owner->ResolveZones(Install, { Index->Zones()[Z] }, Options, Found, Why) || Found.empty()) continue;
            const std::string& Path = Found.front();
            // (a zone held in a package: its package's size and time)
            std::string Package;
            uint64_t Key = 0;
            const fs::path File = PackedZones::Of(Path, Package, Key) ? fs::path(Package) : fs::path(Path);
            std::error_code Ec, Ec2;
            const uintmax_t Size = fs::file_size(File, Ec);
            const auto When = fs::last_write_time(File, Ec2);
            std::lock_guard<std::mutex> G(Lock);
            if (const auto It = Read.find(Path); !Ec && !Ec2 && It != Read.end() && It->second.Size == Size && It->second.When == When)
            {
                Pairs.insert(Pairs.end(), It->second.Pairs.begin(), It->second.Pairs.end());
                continue;
            }
            if (!Parked && !(Parked = Park())) break;
            Kept K{ Size, When, {} };
            {
                // whole (the skins are no asset a partial open is asked for), alone (no zone beside)
                const DiskGame::PartialScope Whole(nullptr);
                DiskGame::ExportOptions O = Options;
                O.ZoneAlone = true;
                std::string Why2;
                if (auto Other = Owner->Open(Path, O, Why2))
                    if (const auto* Skins = dynamic_cast<const BO7Zone*>(Other.get())) K.Pairs = Skins->SkinPairs();
            }
            Counter("skin_zones_read")++;
            Pairs.insert(Pairs.end(), K.Pairs.begin(), K.Pairs.end());
            if (!Ec && !Ec2) Read[Path] = std::move(K);
        }
        if (Parked) Resume();
        for (const auto& B : Bodies)
        {
            const uint64_t H = GameBlackOps7::HashIWAsset(B);
            std::vector<std::string> Heads;
            for (const auto& [Body, Head] : Pairs)
                if (Body == H) Heads.push_back(GameBlackOps7::HashName("xmodel", Head));
            ::CharacterHeads::Add(Out, B, Heads);
        }
        return Out;
    }

    // A head by its name (or xmodel_<hash>): a zone served beside's model, else the zone the install
    // index says holds it (its xmodel part) loaded beside (LoadIndexed), linked, its LODs' surfaces copied
    int64_t BO7Zone::ModelBeside(const std::string& Name, std::string& Shown)
    {
        uint64_t Hash = 0;
        if (const std::string_view P = "xmodel_"; Name.size() > P.size() && Name.compare(0, P.size(), P) == 0 &&
                                                   Name.find_first_not_of("0123456789abcdef", P.size()) == std::string::npos)
            Hash = std::stoull(Name.substr(P.size()), nullptr, 16);
        else
            Hash = GameBlackOps7::HashIWAsset(Name);
        Hash &= Rules().AssetHashMask;
        const auto Find = [&]() -> int64_t {
            for (const auto& S : Beside.All())
                for (const auto& I : S->R.Instances)
                    if (I.Parent < 0 && I.Owner < S->R.OwnerNames.size() && S->R.OwnerNames[I.Owner] == "xmodel" &&
                        (Get<uint64_t>(S->Base + (uint64_t)I.Pos) & Rules().AssetHashMask) == Hash)
                        return (int64_t)(S->Base + (uint64_t)I.Pos - Live().Origin());
            return -1;
        };
        int64_t Pos = Find();
        if (Pos < 0 && !Indexing)
        {
            std::string Error;
            const auto* Loaded = ExportWriters::ZoneProfile(Profile(), Error);
            if (Loaded == nullptr) return -1;
            std::map<std::string, size_t> Counts;
            const size_t Before = Beside.All().size();
            LoadIndexed({ { "xmodel", Hash } }, *Loaded, std::max(Live().Origin() + Image().size(), Beside.End()), Counts);
            if (Beside.All().size() > Before)
            {
                Beside.Link(Walk(), Live().Origin(), Zone(), Rules(), [this](uint64_t Field, uint64_t Value) { Put(Field, Value); }, Counts, {},
                            WholeKeys(), WholeHashes());
                Served(true);
                Counts["model_lods_unlinked_beside"] += LinkLods();
                Pos = Find();
            }
            for (const auto& [K, N] : Counts) Counter(K) += N;
        }
        if (Pos >= 0) Shown = AssetName(DiskGame::Kind::Model, Pos);
        return Pos;
    }

    std::string BO7Zone::AnimOwnerFacts() const
    {
        using IwctxAnimOwners::Json;
        std::vector<IwctxAnimOwners::Served> All{ { Name(), Image(), Live().Origin(), &Walk() } };
        // the zones served beside, their script strings registered (a character's names)
        std::string Error;
        const auto* Tables = ExportWriters::ZoneProfile(Profile(), Error);
        for (const auto& S : Beside.All())
        {
            All.push_back({ S->Name, S->Bytes, S->Base, &S->R });
            if (Tables != nullptr) IwctxReaders::RegisterScriptStrings(IwctxReaders::ZoneStrings(S->Bytes, Tables->Profile.Dir));
        }
        const IwctxAnimOwners::Zones Zones(std::move(All), AnimOwnerLayout(Family));
        Json F = Zones.Facts();
        F["reader_key"] = IndexKey();   // (the shared zones' facts kept on disk under it)
        F["beside"] = std::any_of(Beside.All().begin(), Beside.All().end(), [](const auto& S) { return S->Before; });
        std::vector<std::pair<std::string, Json>> Read;
        if (const auto* E = ExporterOf(DiskGame::Kind::ScriptBundles); E != nullptr && !IwctxAnimOwners::ReadingShared())
            IwctxAnimOwners::ReadExported(*E, DiskGame::Kind::ScriptBundles, Read);
        for (const auto& [Stem, B] : Read)
            IwctxAnimOwners::AddScenes(F, B, B.value("name", std::string()).empty() ? Stem : B.value("name", std::string()),
                                       [&Zones](const std::string& N) { return Zones.CompositeModels(N); });
        Read.clear();
        if (const auto* E = ExporterOf(DiskGame::Kind::AiTypes)) IwctxAnimOwners::ReadExported(*E, DiskGame::Kind::AiTypes, Read);
        for (const auto& [Stem, A] : Read) IwctxAnimOwners::AddCharacterNames(F, A);
        std::vector<IwctxReaders::MapEntity> Ents;
        EntityStrings(Ents);
        MapEntities(Ents);
        IwctxAnimOwners::AddMapEntities(F, Ents);
        return F.dump();
    }

    // The perks kind (Games/BO7/Perks.h): each perk's settings tree (its key/value table at
    // Family.PerkTable, read as the script bundles are; the table loader 0x3887a40), its proven
    // fields named with their units; then perks/<zone>/perk_effects.json (the effect fields of every
    // perk of the zone) and, for a zone holding the private match menus (global), match_options.json:
    // each match option's values and default (commonOption.maxHealth: the base maximum health)
    void BO7Zone::ExportsPerks(const ScriptBundleLayout& Bundles, const std::function<std::string(const std::string&)>& Decrypted)
    {
        using Json = BO7Perks::Json;
        auto Effects = std::make_shared<Json>(Json::array());
        BundleOwner Perk{ "perk", Family.PerkTable, -1, {}, Family.PerkAssets, [](const std::string& Name) { return GameBlackOps7::HashIWAsset(Name); } };
        Perk.Annotate = [Effects](Json& Tree) { BO7Perks::Annotate(Tree, *Effects); };
        ExportsBundleTrees(DiskGame::Kind::Perks, { Perk }, Bundles, Decrypted);
        const auto Trees = *ExporterOf(DiskGame::Kind::Perks);
        Exports(DiskGame::Kind::Perks, [this, Trees, Effects](const DiskGame::Context& C, DiskGame::Totals& T) {
            *Effects = Json::array();
            Trees(C, T);
            if (C.OnTree) return;
            const fs::path Dir = fs::path(C.KindDir(DiskGame::Kind::Perks)) / ExportNaming::SafeFileName(Name());
            auto& Kt = T.Kinds[DiskGame::Kind::Perks];
            const auto Write = [&](const char* File, const Json& J) {
                const std::string S = J.dump(1, '\t', false, nlohmann::json::error_handler_t::replace) + "\n";
                if (ExportWriters::WriteBytes(Dir / File, (const uint8_t*)S.data(), S.size())) Kt.Written++;
                else T.Fail(Name(), DiskGame::Kind::Perks, File, "write failed");
            };
            if (!Effects->empty())
            {
                Json J;
                J["source"] = "the zone's perk assets: their key/value table's fields whose name is proven (FNV-1a 64 of the name = the key); "
                              "the unit and meaning come from the name and the perk's in-game text, the scripts reading them are not shipped";
                J["perks"] = *Effects;
                Write("perk_effects.json", J);
                Counter("perks_with_effects") += Effects->size();
            }
            // the private match menus are script bundles of this zone, read in memory
            if (const auto* B = ExporterOf(DiskGame::Kind::ScriptBundles))
            {
                std::vector<std::pair<std::string, Json>> Read;
                IwctxAnimOwners::ReadExported(*B, DiskGame::Kind::ScriptBundles, Read);
                if (Json O = BO7Perks::MatchOptions(Read); !O.is_null())
                {
                    Counter("match_options") += O["options"].size();
                    Write("match_options.json", O);
                }
            }
        });
    }

    // camo (0x4f8, Black Ops 6's 0x4e0 and Modern Warfare 4's alike): its name hash at 0, 36 image
    // pointers from 8 to 0x120 (a slot it does not use null; one naming an image of another zone by
    // its hash: the engine's 1x1 fill-ins): 5 kinds of 7 layers, then the UV distortion map; a
    // materialanimation at 0x128 (an animated camo's); its layers IwCamoLayers'.
    // Rosette (sat_camo_prestige_183, the REV-46's prestige master camo) holds four images of its own
    // (0x48 a normal map and 0x80 a spot mask, 2048 square; 0xb0 a starfield, 1024; 0xb8 the spots'
    // outline, 2048) and five fill-ins; its camo item (a scriptbundle, IwCamoItems) names its display
    // name, icon (ui_sat_camo_prestige_183), weapon (sat_sm_gecko) and level (250)
    ZonekitZone::CamoLayout BO7Zone::Camos()
    {
        ZonekitZone::CamoLayout L;
        L.ImagesFrom = 8, L.ImagesTo = Family.CamoImagesTo;
        L.Assets = Family.CamoAssets;
        if (Family.CamoLayers != nullptr)
            L.Extra = [this](int64_t Camo, nlohmann::ordered_json& Out) {
                IwCamoLayers::Describe(Image(), Camo, Family.CamoLayers(), [this](int64_t Field) { return Off(PointerAt(Field)); }, Out);
            };
        L.HashName = [](const std::string& Type, uint64_t Hash) { return GameBlackOps7::HashName(Type == "image" ? "ximage" : Type.c_str(), Hash); };
        L.Describe = [this](const std::map<uint64_t, std::string>& Camos, std::map<uint64_t, nlohmann::ordered_json>& Out) {
            // (the display names as the install index kept them, in the install's language)
            const auto Index = Owner != nullptr && !Install.empty() ? DiskGame::ZoneIndex::Kept(*Owner, Options, Install) : nullptr;
            IwCamoItems::Describe(Camos, CamoItems(), 0x7FFFFFFFFFFFFFFFull, ExporterOf(DiskGame::Kind::ScriptBundles), Index.get(), Out);
        };
        L.ItemAt = [this](int64_t Camo) { return IwCamoItems::PlaceOf(CamoItems(), At<uint64_t>(Image(), Camo) & 0x7FFFFFFFFFFFFFFFull); };
        return L;
    }

    const std::map<uint64_t, IwCamoItems::Item>& BO7Zone::CamoItems() const
    {
        const std::lock_guard<std::mutex> G(CamoItemsLock);
        if (CamoItemsRead) return *CamoItemsRead;
        std::set<uint64_t> Ids;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "camo")) Ids.insert(At<uint64_t>(Image(), I.Pos) & 0x7FFFFFFFFFFFFFFFull);
        CamoItemsRead.emplace();
        if (!Ids.empty())
            *CamoItemsRead = IwCamoItems::Find(BundleItems(ScriptBundleLayout(), IwCamoItems::RefKey(), [this](const std::string& Raw) { return Decrypted(Raw); }),
                                               Ids, GameBlackOps7::HashIWAsset);
        const_cast<BO7Zone*>(this)->Counter("camo_items") += CamoItemsRead->size();
        return *CamoItemsRead;
    }

    // Black Ops 7 (Call of Duty HQ's cod25): every offset of the family's zone is its own
    const BO7Family::Spec& BlackOps7()
    {
        static const BO7Family::Spec S = [] {
            BO7Family::Spec S;
            S.Id = "bo7", S.Title = "Call of Duty: Black Ops 7", S.Engine = "BO7", S.LiveGame = "BO7";
            S.Profile = "bo7", S.Folder = "cod25", S.Exe = "cod25/cod25-cod.exe";
            // the install read holds no campaign zone (cod25: mp_, zm_ and their ingame zones only)
            S.PartlyTested = "Tested on multiplayer and zombies only: campaign assets may be incomplete";
            // the package index's names, its bo7_names.wni among them: names found for the game's
            // hashes in its own strings and the index's (cod-hash-recovery; the hash packages)
            S.NamePackages = { "bo7_names.wni" };
            // soundbank (0x40): aliases 0x20 (u32 count 0x34) of 0x48 {entries 0x10, hash 0x18, u16
            // count 0x34}, an entry 0x30 with its sndasset at 0x20
            S.SoundLinks = { 0x20, 0x34, 0x48, 0x18, 0x10, 0x34, 0x30, 0x20 };
            S.Techsets = &BO7::TechsetFormat;
            S.VfxLayout = &BO7::VfxLayout;
            S.MapLook = true;
            // scriptable (0xd8, its loader 0x3888d90) and scriptablevariant (0x58, 0x388f490): no
            // key/value table, dumped by offset
            S.Scriptables = { { "scriptable" }, { "scriptablevariant" } };
            // the weapon assets as struct dumps, a weapon's name at 8, an attachment's at 0x248, its
            // tunables, accuracy, blueprints named after it; the fields proven so far named (WeaponFields)
            S.Weapons = { { "weapon", 8, BO7Zone::WeaponFields() }, { "attachment", 0x248, BO7Zone::AttachmentFields() },
                          { "weapontunables", -1, BO7Zone::TunablesFields() }, { "weaponaccuracy" }, { "weapontrigger" }, { "weaponarchetype" },
                          { "weaponblueprint", -1, BO7Zone::WeaponBlueprintFields() }, { "attachmentblueprint", -1, BO7Zone::AttachmentBlueprintFields(), 0x40 },
                          { "grappleweapontunables" }, { "deployableweaponconfig" }, { "animpkg", -1, BO7Zone::AnimPkgFields() },
                          // the suit a player state's 0x1a48 indexes (0x4528a40: DB find, type 0x51); 0x43cde50
                          // returns 0xe18 as the sprint multiplier (0xdec under a perk; a dvar >= 0
                          // overrides both, default -1.0), 0x43a28f0 multiplies 0xe78 in when super
                          // sprinting. Its name hash is at 0x20 (+0 is a key table the zone's suits share)
                          { "suit", -1, { { "0x0e18", { "sprint_speed_multiplier", "f32" } }, { "0x0e78", { "super_sprint_speed_multiplier", "f32" } } }, 0x20 } };
            S.Stats = [] { return &BO7Zone::StatsLayout(); };
            return S;
        }();
        return S;
    }

    const BO7Family::Game Game(BlackOps7());
    const DiskGame::Registration Registered(Game);
}

std::unique_ptr<DiskGame::IDiskZone> BO7Family::Game::Unopened() const
{
    return std::make_unique<BO7Zone>(std::string(), S);
}

std::string BO7Family::HqRoot(const std::string& Install, const char* Folder)
{
    // Steam's Call of Duty HQ: cod25, cod26, sp26 at its root; Battle.net's Call of Duty: the same in
    // _retail_ (beside _beta_, the open beta's cod26, and a .build.info whose CASC storage holds none
    // of them)
    std::error_code Ec;
    if (Install.empty() || *Folder == 0 || fs::is_directory(fs::path(Install) / Folder, Ec)) return Install;
    std::string Found;
    for (const auto& E : fs::directory_iterator(Install, fs::directory_options::skip_permission_denied, Ec))
        if (E.is_directory(Ec) && fs::is_directory(E.path() / Folder, Ec))
        {
            if (ExportNaming::Lower(E.path().filename().string()) == "_retail_") return E.path().string();
            if (Found.empty()) Found = E.path().string();
        }
    return Found.empty() ? Install : Found;
}

bool BO7Family::Game::ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                                std::string& Error) const
{
    if (!IDiskGame::ListZones(Install, Options, Names, Error)) return false;
    std::error_code Ec;
    const fs::path Root = HqRoot(Install, S.Folder);
    if (fs::is_directory(Root / S.Folder, Ec))
    {
        // (another title's zones walked with this one's tables read as garbage: Modern Warfare 4's
        // campaign and multiplayer share the root, Black Ops 7's and a beta's are beside them)
        const auto Norm = [](std::string N) {
            N = ExportNaming::Lower(N);
            std::replace(N.begin(), N.end(), '/', '\\');
            return N;
        };
        const std::string Prefix = Norm((Root / S.Folder).lexically_relative(Install).string());
        std::erase_if(Names, [&](const std::string& N) {
            const std::string L = Norm(N);
            return L.size() <= Prefix.size() || L.compare(0, Prefix.size(), Prefix) != 0 || L[Prefix.size()] != '\\';
        });
        if (Names.empty()) Error = std::string("no ") + S.Folder + " fast file in " + Install;
        if (Names.empty()) return false;
    }
    // then the zones held in its packages (Games/BO7/PackedZones.cpp), as <package>\<name>.ff
    if (const auto Packed = PackedZones(Install, Options))
        for (const auto& Z : Packed->Zones) Names.push_back(Z.Listed());
    return true;
}

// the string cipher's strings (DiskGame::EnsureStringCipher): the zones' script strings
const DiskGame::CipherSource* BO7Family::Game::CipherStrings() const
{
    static std::mutex Lock;
    static std::map<std::string, std::unique_ptr<DiskGame::CipherSource>> Sources;
    const std::lock_guard<std::mutex> G(Lock);
    auto& Source = Sources[S.Profile];
    if (!Source) Source = std::make_unique<DiskGame::CipherSource>(IwctxReaders::ScriptStringCipher(S.Profile, S.Exe));
    return Source.get();
}

std::unique_ptr<DiskGame::IDiskZone> BO7Family::Game::Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const
{
    // the packages the readers stream mesh and image data from (--install: the game's folder or the HQ install)
    auto Packages = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XSUBCache>(HqRoot(Options.Install, S.Folder));
    if (!Options.Install.empty() && Packages == nullptr)
    {
        Error = "could not open the packages of " + Options.Install;
        return nullptr;
    }
    auto Zone = std::make_unique<BO7Zone>(Path, S);
    Zone->ServesPackages(std::move(Packages));
    // (--install: where the global zones are when not beside the level, whose index LoadIndexed reads)
    Zone->SetInstall(this, Options, Options.Install);
    Zone->Indexing = Options.Indexing;
    if (!Zone->Open(Error)) return nullptr;
    return Zone;
}

// the anims' sets, characters, scenes and entities (Games/IW/IwctxAnimOwners.h): a zone's own
// facts, then those of the mode's shared zones when it did not serve them beside itself (a
// level serves its global zones)
std::vector<std::string> BO7Family::Game::AnimOwnerDocuments() const
{
    return { IwctxAnimOwners::DocumentName };
}
void BO7Family::Game::AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const
{
    IwctxAnimOwners::Fill(*this, Options, Zones, Out, [this, &Options](const std::string& Zone, const IwctxAnimOwners::Json& Facts) {
        if (Facts.value("beside", false)) return std::vector<std::string>();
        if (!S.AnimZones.empty()) return IwctxAnimOwners::SharedZones(Zone, HqRoot(Options.Install, S.Folder), S.Folder, S.AnimZones, S.AnimZones);
        return IwctxAnimOwners::SharedZones(Zone, HqRoot(Options.Install, S.Folder), S.Folder, { "global_shared_mp", "ingame_shared_mp", "ingame_zm" },
                                            { "global_shared_mp", "ingame_shared_mp", "ingame_mp" });
    });
}
