#include "stdafx.h"

// Modern Warfare III (2023) on the disk template: the family it makes with Modern Warfare II
// (MWIIIFamily.h), its two builds (profiles mwiii, mwiii_sp) and what it alone has, served to the live
// readers (GameModernWarfare6.cpp), streamed data from the install's .xsub packages.

#include "Games/Common/MeshDecode.h"
#include "CoDAssets.h"
#include "DiskGame.h"
#include "Games/MWIII/MWIIICamo.h"
#include "Games/MWIII/MWIIIFamily.h"
#include "Games/MWIII/TechsetFormat.h"
#include "Games/MWIII/VfxLayout.h"
#include "ExportWriters.h"

#include "GameModernWarfare6.h"
#include "GameModernWarfare6Structures.h"
#include "MapLive.h"
#include "ScriptExport.h"
#include "Strings.h"
#include "WraithNameIndex.h"

#include "Games/IW/IwAnimOwners.h"
#include "Games/IW/IwCamoBook.h"
#include "Games/IW/IwCamoItems.h"
#include "Games/IW/IwCamoLayers.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwEntityKeys.h"
#include "Games/IW/IwPieces.h"
#include "Games/IW/IwWeaponStats.h"
#include "Games/IW/IwTerrain.h"

#include <charconv>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>

#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace
{
    namespace fs = std::filesystem;

    using DiskGame::Context;
    using DiskGame::Kind;
    using DiskGame::Totals;
    using MWIIIFamily::HashMask;
    using MWIIIFamily::Spec;

    const Spec& Multiplayer()
    {
        static const Spec Build = [] {
            Spec S;
            S.Id = "mwiii", S.Title = "Call of Duty: Modern Warfare III (2023)", S.Engine = "MWIII";
            S.Profile = "mwiii", S.Folder = "cod23", S.Exe = "cod23-cod.exe";
            S.Read = { &MWIIIFamily::SetupOnce<&GameModernWarfare6::PerformInitialSetup>, &GameModernWarfare6::ReadXMaterial, &GameModernWarfare6::LoadXImage };
            // XModel (0xe8, MW6XModelMP): its packed skeleton
            S.ModelBones = 0x70, S.ModelLods = 0x98;
            // Material (0x78, MW6XMaterialMP): slots {u8 semantic, u8 image} 0x28, image pointers 0x30 (count u8 0x1b)
            S.MatImageCount = 0x18, S.MatTechset = 0x20, S.MatSlots = 0x28, S.MatImages = 0x30, S.MatTableCount = 0x1b;
            S.MatFlags = 0xc, S.MatRowSlots = 0x38, S.MatRowCount = 0x19, S.MatRows = 0x40;
            S.SoundOpus = MW6SoundOpus;
            S.VfxLayout = &MWIII::VfxLayout;
            // GfxWorld (gfx_map, 0x4fd8); a surface 40 bytes
            S.Level.Surfaces = 0xc0, S.Level.SurfArray = 0x70, S.Level.SurfMaterials = 0x98, S.Level.SurfData = 0xa8, S.Level.SurfSize = 40;
            S.Level.DtXyz = 40, S.Level.DtNormals = 44, S.Level.DtColors = 52, S.Level.DtUvs = 56;
            S.Level.Statics = 0x230, S.Level.Splines = &IwSplines::ModernWarfareIII();
            S.Level.TrLightmap = 0x50, S.Level.TrVolumes = 0x80;
            S.Level.ClipShapeList = 0xc8, S.Level.ClipShapeListSize = 0xc4;   // (col_map 0x2210, 0x3b25c70)
            // com_map: count u32 0x6c, 0xc8-byte records at 0x70
            auto& Lights = S.Level.Lights;
            Lights.Count = 0x6c, Lights.Array = 0x70, Lights.Size = 0xc8, Lights.TypeAt = 0;
            Lights.Color = 28, Lights.Dir = 40, Lights.Origin = 64, Lights.Radius = 76, Lights.CosHalfFov = 104;
            // as they were, unlike Modern Warfare II's (Spec)
            S.MapMeshesBeside = false, S.FxMaterialsElsewhere = false;
            return S;
        }();
        return Build;
    }

    // The campaign's build (older): its XModel (0x190, MW6XModel), its material (MW6XMaterialSP) of records
    // {u32 semantic, image *}, its xanim the multiplayer's 0xd0; its vfx tables are the multiplayer's
    // (functions aside) but for the inline material, which the live reader reads by the build
    const Spec& Campaign()
    {
        static const Spec Build = [] {
            Spec S = Multiplayer();
            S.Id = "mwiii_sp", S.Title = "Call of Duty: Modern Warfare III (2023) (campaign)";
            S.Campaign = true, S.Profile = "mwiii_sp", S.Folder = "sp23", S.Exe = "sp23/sp23-cod.exe";
            S.ModelBones = 0xc8, S.ModelLods = 0x110;
            S.MatTechset = 0x28, S.MatSlots = -1, S.MatTableCount = -1, S.MatFlags = -1, S.MatRowCount = -1;
            // its transient zones (4 666 of sp23's) are not indexed (the multiplayer's 14 468 are); its
            // material kind is not read
            S.MeshesBeside = false, S.DefinesMaterials = true;
            return S;
        }();
        return Build;
    }

    class MWIIIZone final : public MWIIIFamily::FamilyZone
    {
    public:
        MWIIIZone(const std::string& Path, const Spec& Build) : FamilyZone(Path, Build)
        {
            // gscobj {hash, u32 len 8, bytes 0x10}: a GSCOBJ acts decompiles, its string literals
            // decrypted with the dumped exe
            Exports(Kind::Script, [this](const Context& C, Totals& T) {
                constexpr Scripts::Vm Vm{ Scripts::Tool::Acts, "", "pc", "c", "cod23-cod_dump.exe" };
                ExportScripts(C, T, Vm, { { "gscobj", [this](int64_t Pos, Scripts::Script& S) {
                                  S.Compiled = true;
                                  return BytesAt(PointerAt(Pos + 0x10), At<uint32_t>(Image(), Pos + 8), S.Bytes);
                              } } });
            });
            // the campaign build's layouts (material 0x70...) are not read
            if (!S.Campaign) ExportsTechsets(MWIII::TechsetFormat());
            const auto Decrypt = [this](const std::string& Raw) { return Decrypted(Raw); };
            // camo (0x1d0): its name hash at 0, 13 image pointers from 0x10 to 0x70 (an image inline or a
            // name-only header), two vfx at 0x1a0 and 0x1c0, a materialanimation at 0x1c8
            {
                CamoLayout L;
                L.ImagesFrom = 0x10, L.ImagesTo = 0x78;
                L.Assets = { { "vfx", 0x1a0 }, { "vfx2", 0x1c0 }, { "materialanimation", 0x1c8 } };
                // (the campaign's camos not held against its zones: no layers written)
                if (!S.Campaign)
                    L.Extra = [this](int64_t Camo, nlohmann::ordered_json& Out) {
                        const auto To = [this](int64_t Field) { return Off(PointerAt(Field)); };
                        IwCamoLayers::Describe(Image(), Camo, IwCamoLayers::ModernWarfareIII(), To, Out);
                        MWIIICamo::Grids(Image(), Camo, To, Out);
                    };
                L.HashName = [](const std::string& Type, uint64_t Hash) {
                    return CoDAssets::GetHashedName(Type == "image" ? "ximage" : Type == "vfx2" ? "vfx" : Type.c_str(), Hash & HashMask);
                };
                L.Describe = [this](const std::map<uint64_t, std::string>& Camos, std::map<uint64_t, nlohmann::ordered_json>& Out) {
                    const auto Index = Owner != nullptr && !Install.empty() ? DiskGame::ZoneIndex::Kept(*Owner, Options, Install) : nullptr;
                    IwCamoItems::Describe(Camos, CamoItems(), HashMask, ExporterOf(Kind::ScriptBundles), Index.get(), Out);
                };
                L.ItemAt = [this](int64_t Camo) { return IwCamoItems::PlaceOf(CamoItems(), At<uint64_t>(Image(), Camo) & HashMask); };
                ExportsCamos(std::move(L));
            }
            // the weapon assets as struct dumps: a weapon's name at 8, its definition inline behind 0x20
            // (no weapontunables asset), an attachment's name at 8; the fields the weapon stats prove
            // named (StatsLayout)
            {
                const auto& L = StatsLayout();
                const auto Named = [&](const char* Type) { return IwWeaponStats::DumpFields(L, Type); };
                ExportsStructDumps(Kind::Weapons,
                                   { { "weapon", 8, Named("weapon") }, { "attachment", 8, Named("attachment") }, { "weaponaccuracy" },
                                     { "weapontrigger" }, { "weaponblueprint" }, { "attachmentblueprint" }, { "animpkg", -1, Named("animpkg") },
                                     { "suit" } },
                                   Decrypt);
            }
            // the weapon stats table: this zone's facts, then the table rebuilt from every zone's
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) {
                LearnPartModelNames();
                IwWeaponStats::ZoneView V;
                V.Image = &Image();
                V.Walk = &Walk();
                V.Off = [this](uint64_t A) { return Off(A); };
                V.Text = [this](int64_t Field) {
                    const std::string S = TextAt(Field);
                    return S.empty() ? S : Decrypted(S);
                };
                V.LocalizeText = [this](int64_t Pos) {
                    std::string Key, Text;
                    LocalizeEntry(Pos, Key, Text);
                    return Text;
                };
                IwWeaponStats::Export(StatsLayout(), V, fs::path(FastFilePath()).stem().string(), C, T);
            });
            if (S.Campaign) return;
            // scriptbundle (0x30): its table at 0x10 {u32 count 0, keys' FNV-1a 64 8, script identifier
            // hashes 0x10, entries {u8 type, value at 8} 0x18}. The types as getscriptbundle's converter
            // 0x315a600 hands them to script: 1 and 2 an int (two adders with the same code), 3 a float,
            // 4 and 5 a string record (a localized string's, a string's), 6 a table, 7 a keyed table, 8 an
            // array {u32 count 0, 16-byte typed entries at 8}, 9 and 10 a record whose first field is its
            // name's string record, 11, 13 and 15 a 64-bit hash, 12 a 32-bit one (raw), 0 and 14 nothing
            ScriptBundleLayout Bundles;
            Bundles.Count = 0, Bundles.Keys = 8, Bundles.ScriptHashes = 0x10, Bundles.Entries = 0x18;
            Bundles.ArrayType = -1, Bundles.ArrayElements = 8, Bundles.ArrayCount = 0, Bundles.ArrayStride = 0x10;
            Bundles.Types = { BundleValue::Raw,    BundleValue::Int,  BundleValue::Int,         BundleValue::Float, BundleValue::String,
                              BundleValue::String, BundleValue::Struct, BundleValue::KeyedStruct, BundleValue::Array, BundleValue::Anim,
                              BundleValue::Anim,   BundleValue::Hash, BundleValue::Raw,         BundleValue::Hash,  BundleValue::Raw,
                              BundleValue::Hash };
            ExportsScriptBundles(Bundles, Decrypt);
            CamoBundles = Bundles;
            // mapinfo (0xa0, 0x3af4520): the scriptbundle table at 0x80; string fields 8 to 0x28 and
            // 0x38, an image at 0x30 (8 the map, 0x10 its name's localize key, 0x18 its description's,
            // 0x20 its game types, 0x28 its loading image's name: their values on the 106 mapinfos of
            // code_post_gfx). Named by the IW asset hash of the map (Black Ops 7's HashIWAsset), the
            // hash at 0 of each
            ExportsBundleTrees(Kind::MapInfo,
                               { { "mapinfo", 0x80, -1,
                                   { { "map", 0x08 }, { "display_name", 0x10 }, { "description", 0x18 }, { "gametypes", 0x20 },
                                     { "loading_image_name", 0x28 }, { "0x38", 0x38 } },
                                   { { "loading_image", 0x30 } },
                                   [](const std::string& Name) { return IwctxReaders::AssetHash(Name); } } },
                               Bundles, Decrypt);
            // aitype (0xf8, 0x3ad9cc0): the scriptbundle table at 0xa0, a string at 0x30
            ExportsBundleTrees(Kind::AiTypes, { { "aitype", 0xa0, -1, { { "0x30", 0x30 } }, {}, nullptr } }, Bundles, Decrypt);
            ExportsFamilyMaterials();
        }

        // its characters' bodies and heads (IwAnimOwners::BodyHeads of its facts document)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Documents(Docs);
            return IwAnimOwners::BodyHeads(IwAnimOwners::FromDocuments(Docs));
        }

        // the models its scriptable attaches (Games/IW/IwPieces.h)
        std::vector<WornPiece> WornPieces(int64_t Pos) override
        {
            std::vector<WornPiece> Out;
            for (const auto& P : IwPieces::Of(S.Campaign ? IwPieces::ModernWarfare3Campaign : IwPieces::ModernWarfare3, Locate(), Live().Addr((uint64_t)Pos)))
                Out.push_back({ Live().Contains(P.Model) ? AssetName(Kind::Model, (int64_t)(P.Model - Live().Origin())) : CoDAssets::GetHashedName("xmodel", P.Model & HashMask), P.Tag });
            return Out;
        }

        // its string tables, and its anim sets and characters for the anim owners (Games/IW/IwAnimOwners.h)
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            if (S.Campaign) return;
            const IwAnimOwners::Facts F = AnimOwnerFacts();
            if (!F.Empty()) Out.emplace_back(IwAnimOwners::DocumentName, IwAnimOwners::Write(F));
        }
        IwAnimOwners::Facts AnimOwnerFacts() const;

        // the weapon stats' layout (Games/IW/IwWeaponStats.h)
        const IwWeaponStats::Layout& StatsLayout() const { return S.Campaign ? CampaignStats() : MultiplayerStats(); }
        static const IwWeaponStats::Layout& MultiplayerStats();
        static const IwWeaponStats::Layout& CampaignStats();
        static std::unordered_map<uint64_t, std::string>& PartModelNames();
        void LearnPartModelNames() const;

    protected:
        // Corners packed in the transient zone's (0x178) 40-byte index tables 0x38 and packed indices 0x40,
        // indexing its u16 indices 0x30; a surface (40): first index u32 4, table u32 8, table count u16 22,
        // packed index offset u32 36
        bool SurfaceFaces(int64_t TrZone, int64_t Surface, std::vector<MWIIIFamily::Face>& Out) const override
        {
            const auto& Img = Image();
            const int64_t Indices = Off(PointerAt(TrZone + 0x30)), Tables = Off(PointerAt(TrZone + 0x38)), Packed = Off(PointerAt(TrZone + 0x40));
            if (Indices < 0 || Tables < 0 || Packed < 0) return false;
            const uint8_t* Table = Img.data() + Tables + (int64_t)At<int32_t>(Img, Surface + 8) * 40;
            const auto* First = reinterpret_cast<const uint16_t*>(Img.data() + Indices + (int64_t)At<uint32_t>(Img, Surface + 4) * 2);
            for (uint32_t T = 0; T < (uint32_t)Out.size(); T++)
                MeshDecode::UnpackTable40Face(Table, At<uint16_t>(Img, Surface + 22), Img.data() + Packed + At<uint32_t>(Img, Surface + 36), First, T,
                                              *reinterpret_cast<uint32_t(*)[3]>(Out[T].data()));
            return true;
        }
        std::vector<Maps::Entity> ReadEntities(Maps::MapScene& Scene) override;
        // vhmdata's heightmap (Games/IW/IwTerrain.h; the level 0 tile, in the zone)
        void ReadTerrain(Maps::MapScene& Scene) override
        {
            const int64_t Vhm = Root("vhmdata");
            if (Vhm < 0) return;
            IwTerrain::Source Src;
            Src.Locate = Locate();
            std::map<std::string, size_t> Read;
            Src.Pixels = [this](uint64_t A, uint32_t& W, uint32_t& H, std::vector<uint8_t>& Rgba) {
                if (Off(A) < 0) return false;
                const auto Dds = S.Read.Image(XImage_t(ImageUsageType::DiffuseMap, 0, A, std::string()));
                return Dds != nullptr && IwTerrain::RgbaOf(*Dds, W, H, Rgba);
            };
            const int64_t St = Root("stterrain");
            IwTerrain::Read(Scene, Src, Live().Addr((uint64_t)Vhm), St >= 0 ? Live().Addr((uint64_t)St) : 0, IwTerrain::ModernWarfare3, IwTerrain::Options(), Read);
            for (const auto& [K, N] : Read) Counter("map_" + K) += N;
        }
        // its images' records (MW6GfxImage, IwctxReaders' layout) served from the zone's heads, the zone not read
        HeadSpec Heads() const override { return ModernIwHeads(); }
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override
        {
            if (K == DiskGame::Kind::Image) W = ModernIwImageWeight(Pos);
        }
        // a weapon's camos (the multiplayer's)
        IwCamoBook::Camos Wearable() { return { *this, Owner, Options, Install, MWIIICamo::Wears() }; }
        std::shared_ptr<const Materials::ICamo> CamoNamed(const std::string& Name) override { return S.Campaign ? nullptr : Wearable().Named(Name); }
        std::vector<CamoChoice> CamosOf(const std::string& Model) override
        {
            std::vector<CamoChoice> Out;
            if (!S.Campaign) WithMaterialsElsewhere([&] { Out = Wearable().Of(Model, MaterialsOf(Model)); });
            return Out;
        }
        // a camo no index names: by its camo item's ref, else by its images' names (camo_a_02 of
        // camo_a_02_c&defaultspec~...), else by its family's numbering (MWIIICamo::NameOf), each proven by the camo's hash
        std::string AssetName(Kind K, int64_t Pos) const override
        {
            if (K != Kind::Camo) return FamilyZone::AssetName(K, Pos);
            const uint64_t Id = At<uint64_t>(Image(), Pos) & HashMask;
            const std::string Name = CoDAssets::GetHashedName("camo", Id);
            if (Name.rfind("camo_", 0) != 0) return Name;
            if (const auto It = CamoItems().find(Id); It != CamoItems().end()) return It->second.Ref;
            if (const std::string FromImages = CamoFromImages(Pos, Id); !FromImages.empty()) return FromImages;
            const std::string Numbered = MWIIICamo::NameOf(Id);
            return Numbered.empty() ? Name : Numbered;
        }
        // the live material reader (MW6XMaterialMP 0x78: its images by their slots), the usages its
        // particle materials show taken by semantic (mp_jup_shipment_iw9): 8 an emissive grey
        // (vfx_fire_ball_lrg_anim_1_e), 12 a specular map, 34 the transmittance (BC4, 1 - the opacity,
        // 1 at the sprites' corners: vfx_pyro_fireball_mid_01_smoke_t), 67 the ramp the emissive grey
        // looks its colour up in (vfx_ramp_fire_main); 0-3 diffuse and 4-7 normal by the reader
        decltype(Treyarch::EffectZone::Material) Materials() override
        {
            auto Reader = FamilyZone::Materials();
            return [Reader](uint64_t A, Treyarch::EffectZone::MaterialInfo& Out) {
                if (!Reader(A, Out)) return false;
                for (auto& I : Out.Images)
                    I.Usage = I.Semantic == 8 ? "emissive" : I.Semantic == 12 ? "specular" : I.Semantic == 34 ? "transmittance"
                            : I.Semantic == 67 ? "ramp" : I.Usage;
                return true;
            };
        }

    private:
        std::string CamoFromImages(int64_t Pos, uint64_t Id) const
        {
            for (int64_t At0 = 0x10; At0 < 0x78; At0 += 8)
            {
                const int64_t Here = Off(PointerAt(Pos + At0));
                if (Here < 0) continue;
                const std::string Img = AssetName(Kind::Image, Here);
                size_t From = 0;
                while (From < Img.size())
                {
                    const size_t To = std::min(Img.find('&', From), Img.find('~', From));
                    std::string Part = Img.substr(From, To == std::string::npos ? std::string::npos : To - From);
                    // the part, then cut at each '_' from its end
                    while (!Part.empty())
                    {
                        if ((IwctxReaders::AssetHash(Part) & HashMask) == Id) return Part;
                        const size_t Cut = Part.rfind('_');
                        if (Cut == std::string::npos) break;
                        Part.resize(Cut);
                    }
                    if (To == std::string::npos) break;
                    From = To + 1;
                }
            }
            return std::string();
        }
        // the zone's camo items by camo hash (60 bits: IwCamoItems), found once by their "ref" field alone
        ScriptBundleLayout CamoBundles;
        const std::map<uint64_t, IwCamoItems::Item>& CamoItems() const
        {
            const std::lock_guard<std::mutex> G(CamoItemsLock);
            if (CamoItemsRead) return *CamoItemsRead;
            std::set<uint64_t> Ids;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "camo")) Ids.insert(At<uint64_t>(Image(), I.Pos) & HashMask);
            CamoItemsRead.emplace();
            if (!Ids.empty())
                *CamoItemsRead = IwCamoItems::Find(BundleItems(CamoBundles, IwCamoItems::RefKey(), [this](const std::string& Raw) { return Decrypted(Raw); }), Ids,
                                                   [](const std::string& N) { return IwctxReaders::AssetHash(N) & HashMask; });
            const_cast<MWIIIZone*>(this)->Counter("camo_items") += CamoItemsRead->size();
            return *CamoItemsRead;
        }
        mutable std::optional<std::map<uint64_t, IwCamoItems::Item>> CamoItemsRead;
        // its camos' display names, their weapons' and unlocks' texts (IwCamoItems), in its language zone
        // (its localize keys: the names' 60-bit hashes, LocalizeEntry's)
        void Labels(std::vector<LabelAsk>& Out) const override
        {
            const auto& Items = CamoItems();
            const std::string Stem = fs::path(FastFilePath()).stem().string();
            const auto Localized = [](uint64_t H) {
                const auto Found = CoDAssets::AssetNameCache.NameDatabase.find(H & HashMask);
                return Found != CoDAssets::AssetNameCache.NameDatabase.end() ? Found->second : std::format("localize_{:x}", H & HashMask);
            };
            const auto Hash = [](const std::string& N) { return IwctxReaders::AssetHash(N) & HashMask; };
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "camo")) continue;
                const auto It = Items.find(At<uint64_t>(Image(), I.Pos) & HashMask);
                if (It == Items.end())
                {
                    const std::string Name = AssetName(Kind::Camo, I.Pos);
                    std::vector<std::string> Keys;
                    for (const auto& K : MWIIICamo::NameKeys(Name)) Keys.push_back(Localized(Hash(K)));
                    Out.push_back({ { Kind::Camo, Name }, "name", std::move(Keys), MWIIICamo::NameZones() });
                    continue;
                }
                IwCamoItems::Asks({ Kind::Camo, AssetName(Kind::Camo, I.Pos) }, It->second, Stem, Localized,
                                  [&](const std::string& W) { return IwCamoItems::WeaponKeys(W, Hash, Localized); }, Out);
            }
        }
        mutable std::mutex CamoItemsLock;
    };

    // The weapon stats' layout: offsets read off mwiii_flat.exe's code (RVAs of cod23-cod_dump.exe),
    // its GSC builtins (jup hashes) and the weapon stats UI 0x6eecfc0 calling each getter, the
    // getters matched to Black Ops 6's by their code. No weapontunables asset: the weapon (0x578, the
    // table 0x14de7e50) and its definition (behind 0x20, the table 0x14de9370) hold the fields.
    // The default parts' model names (weapon_default_parts.csv): a part's models are named by hash
    // (IwctxReaders::AssetHash), the hash packages lack most of them, and each sits in a transient zone
    // named after it (mp_av_<view model>_tr.ff, mp_aw_<world model>_tr.ff, Black Ops 7's convention):
    // the zone file names beside this zone name them, by hash equality only.
    std::unordered_map<uint64_t, std::string>& MWIIIZone::PartModelNames()
    {
        static std::unordered_map<uint64_t, std::string> Names;
        return Names;
    }
    void MWIIIZone::LearnPartModelNames() const
    {
        static std::once_flag Once;
        std::call_once(Once, [this] {
            std::error_code Ec;
            for (const auto& E : fs::directory_iterator(fs::path(FastFilePath()).parent_path(), Ec))
            {
                const std::string Stem = ExportNaming::Lower(E.path().stem().string());
                if (E.path().extension() != ".ff" || Stem.size() < 10 || !Stem.ends_with("_tr") ||
                    !(Stem.starts_with("mp_av_") || Stem.starts_with("mp_aw_")))
                    continue;
                const std::string Model = Stem.substr(6, Stem.size() - 9);
                PartModelNames().emplace(IwctxReaders::AssetHash(Model), Model);
            }
        });
    }

    const IwWeaponStats::Layout& MWIIIZone::MultiplayerStats()
    {
        static const IwWeaponStats::Layout L = [] {
            using F = IwWeaponStats::Field;
            constexpr auto Def = F::In::Def, Weapon = F::In::Weapon;
            IwWeaponStats::Layout L;
            // weapon: name 8, definition 0x20, display name key 0x40 (a string; hashed as the localize
            // keys are); 16 slots at 0x58 + slot * 0x10 {u32 count 0, attachment ** 8} (0x640d390)
            L.WeaponName = 8, L.WeaponDef = 0x20, L.WeaponDisplay = 0x40, L.Slots = 0x58, L.SlotList = 8, L.SlotCountAt = 0, L.SlotCount = 16;
            L.DisplayIsKey = true, L.StringIdMask = HashMask;
            L.LocalizeHash = [](const std::string& Key) { return IwctxReaders::AssetHash(Key) & HashMask; };   // (a localize key's hash is an asset name's)
            // definition: class i32 0x39c (weaponclass, 0x640d890), base animation package 0xb8 (0x640e260)
            L.DefClass = 0x39c, L.DefAnimPkg = 0xb8;
            // weaponfiretime (0x6aa5cc0 -> 0x63fbbe0): definition 0x31c (0x334 under u8 0x3f3a and a player
            // state); weaponburstcount (0x640d6f0) 0x3d0, fire type i32 0x3c8 (0x640e5a0, an attachment's
            // +0x2c0 overrides it); weaponclipsize (0x63f9fe0) the weapon's 0x4d8; weaponstartammo
            // (0x64275a0) 0x5dc; weaponmaxammo (0x641d5c0 <- the table 0x64e0940 filled by 0x64e0320 from
            // 0x5fc; game-mode overrides by class, 0x64de2d0, not applied); ADS times the weapon's 0x4b8
            // (in) and 0x4bc (out) (0x63f2e70: 4 times, 0x4c8.. under u8 0x3f35); reload type 0x3f8
            // (0x6407230); getweaponexplosionradius (0x81f77b0 -> 0x63f09e0) 0x1adc, 0x1b74 when u8 0x27e1;
            // sprint-out scale 0x330 (0x63e8ba0, 0x344 under u8 0x3f3a)
            L.FireTime = F(0x31c, Def), L.BurstCount = F(0x3d0, Def), L.FireType = F(0x3c8, Def), L.ClipSize = F(0x4d8, Weapon),
            L.StartAmmo = F(0x5dc, Def), L.MaxAmmo = F(0x5fc, Def), L.AdsTime = F(0x4b8, Weapon), L.AdsOutTime = F(0x4bc, Weapon),
            L.ReloadType = F(0x3f8, Def), L.ExplosionRadius = F(0x1adc, Def), L.ExplosionRadiusAlt = F(0x1b74, Def), L.ExplosionAlt = F(0x27e1, Def),
            L.SprintOutScale = F(0x330, Def);
            // the damage table: records of 10 dwords at D 0x108 by profile (0x63fa700: i32 damages 0-0x10,
            // f32 ranges 0x14-0x20, as it reads the attachments' records; 0x180 for mode 1, 0x1f8 under u8
            // 0x27c); the hit location multipliers inline at D 0x2808, 22 f32 (0x6402500 returns it by
            // default, 0x2860 and the 0x2878.. sets under its flags; its caller 0x880f650 indexes it by
            // the hit location, x 4)
            L.Damage = F(0x108, Def), L.Hit = F(0x2808, Def);
            // attachment: name 8, clip scale 0x7f0 and override block 0x3a8 (i32 at 8; start ammo's at 4,
            // max ammo's at 0), explosion block 0x4b8 (i32 0, alternate 0x2c)
            L.AttachmentName = 8, L.AttClipScale = 0x7f0, L.AttClipOverride = 0x3a8, L.AttExplosion = 0x4b8, L.AttExplosionAlt = 0x2c;
            // default parts: the weapon's default table 0x2c0, 17 entries of 0x10 {u32 count, attachment **}
            // (0x640da80); an attachment's models, xmodel arrays of u32 0x174 entries: world 0x178, view 0x180
            // (0x63f8540)
            L.DefaultSlots = 0x2c0, L.DefaultSlotCount = 17, L.AttWorldModel = 0x178, L.AttViewModel = 0x180, L.AttModelCount = 0x174;
            L.ModelName = [](uint64_t Hash) {
                const auto It = PartModelNames().find(Hash & 0x7FFFFFFFFFFFFFFFull);
                return It != PartModelNames().end() ? It->second : IwctxReaders::HashedName("xmodel", Hash);
            };
            L.NameHash = [](const std::string& Name) { return IwctxReaders::AssetHash(Name); };
            // animation package: block 0x10 (0x640e260); reload_empty 0x6c (0x6422650, 0x70 under trait
            // 0x2df), reload 0x6e (0x6424e80, 0x72 under trait 0x2dc), per-round start 0x84 (0x6424d80)
            // and end 0xac (0x6422a30, 0xb8 under a flag), sprint-out 0x2a2 (0x6427330, 0x292 under a
            // flag), super sprint-out 0x2a4 (0x6427c00)
            L.PkgBlock = 0x10, L.PkgReloadEmpty = 0x6c, L.PkgReload = 0x6e, L.PkgReloadStart = 0x84, L.PkgReloadEnd = 0xac, L.PkgSprintOut = 0x2a2,
            L.PkgSuperSprintOut = 0x2a4;
            // 0xffff is the package's "no time", as in Black Ops 7: left out (empty), not written as 65535
            L.PkgFfffIsNone = true;
            L.Title = "Modern Warfare III weapon stats";
            L.Columns =
                "\nA value its zone was not read for stays empty: the guns are in global_stream_mp, their animation\n"
                "packages in ingame_shared_mp, the display names in the language's global zones. Export those zones into\n"
                "the same --out (a .txt list of zone paths works) and the table is rebuilt from every facts file.\n\n"
                "Columns and units (RVAs of mwiii_flat.exe). This game keeps no weapontunables asset: one set per\n"
                "weapon, its fields in the weapon (W) and its definition (D, behind weapon 0x20).\n"
                "- fire_time_ms: D 0x31c (weaponfiretime 0x6aa5cc0 -> 0x63fbbe0; 0x334 in some states). rpm = 60000 /\n"
                "  fire_time_ms.\n"
                "- burst_count: D 0x3d0 (0x640d6f0). fire_type: D i32 0x3c8 (0x640e5a0; an attachment's +0x2c0\n"
                "  overrides it): 0 auto (weaponisauto), 2 burst, 5 beam (weaponisbeam), 1, 3, 4 semi-auto.\n"
                "- clip_size: W 0x4d8 (weaponclipsize 0x6a9fce0 -> 0x63f9fe0). start_ammo: D 0x5dc (weaponstartammo ->\n"
                "  0x64275a0). max_ammo: D 0x5fc (weaponmaxammo -> 0x641d5c0 reads the table 0x64e0320 fills; game-mode\n"
                "  overrides by class, 0x64de2d0, not applied).\n"
                "- reload_ms, reload_empty_ms: the base animation package (D 0xb8), u16 0x6e and 0x6c of its time block\n"
                "  (0x10; 0x6424e80, 0x6422650), before attachments and perks. A package time of 0xffff is none, as in\n"
                "  Black Ops 7 (its override search skips it): its cell, and the sprint-to-fire times computed from it,\n"
                "  stay empty (the base getter returns it unchanged).\n"
                "- reload_type: D 0x3f8 (0x6407230). For 1 (per round) the stats UI (0x6eecfc0) adds reload_start_ms\n"
                "  (u16 0x84, 0x6424d80) and reload_end_ms (u16 0xac, 0x6422a30).\n"
                "- sprint_to_fire_ms = max(1, (int)(u16 0x2a2 x D 0x330)) (0x6427330, 0x63e8ba0), super_sprint_to_fire_ms\n"
                "  the same with u16 0x2a4 (0x6427c00).\n"
                "- ads_time_ms: W 0x4b8 (aiming in), ads_out_time_ms: W 0x4bc (aiming out) (0x63f2e70 reads 4 times there).\n"
                "- explosion_radius_m: getweaponexplosionradius (0x81f77b0 -> 0x63f09e0): D 0x1adc, or 0x1b74 when u8\n"
                "  D 0x27e1 is set; an attachment's block 0x4b8 overrides it. Inches / 39.37. Empty when 0.\n"
                "- damage_max .. damage_min at range_*: D 0x108, the record of profile 0 (0x28: i32 damages 0-0x10, f32\n"
                "  ranges 0x14-0x20; 0x63fa700 returns the five damages, the ranges and the f32 0x24 the same way for an\n"
                "  attachment's record); i32 0 is the min, 0x10 the max (the record Modern Warfare 2019's min and max\n"
                "  damage builtins read). Ranges in inches / 39.37, a range of 0 unused. The mode 1 record (D 0x180),\n"
                "  the one under u8 D 0x27c (0x1f8), the other profiles and the attachments' records are not applied.\n"
                "- hit_*: 22 f32 inline at D 0x2808 (0x6402500 returns it when its flags are clear: 0x2860, 0x2878,\n"
                "  0x28d0, 0x28e8, 0x2940, 0x2958, 0x29b0 are the other sets; an attachment's 0x7c0 / 0x7c8 first: not\n"
                "  applied), indexed by the hit location (0x880f650: table + location x 4), in the family's order.\n"
                "- Not proven for this game (empty): muzzle velocity, movement scales and speeds, first raise, raise,\n"
                "  drop and reload add times, the tunables sets and tags.\n";
            L.DefaultPartsNotes =
                "\nweapon_default_parts.csv: the parts a weapon is built with when no blueprint (variant) is chosen: one\n"
                "row per default attachment, with that attachment's own models (the models to assemble).\n"
                "- slot, attachment: 0x640da80 returns the weapon's default table, W 0x2c0 (an equipped attachment's\n"
                "  +0x798 replaces it), 17 entries of 0x10 {u32 count 0, attachment ** 8}, entry s for slot s (the\n"
                "  slot table's shape, W 0x58); its caller 0x2a378ee takes every attachment of every entry's list.\n"
                "- world_model, view_model: 0x63f8540 (attachment, blueprint index, view; 0x63f86b0 the view one)\n"
                "  returns, for blueprint index 0, the first entry of the attachment's xmodel array +0x180 (view) or\n"
                "  +0x178 (world) when its u32 count +0x174 is not 0; an index k > 0 takes the k-th attachmentblueprint\n"
                "  of the attachment's list (+0x38, count +0x30, used when byte +0x34 is set), its +0x28 (view) or\n"
                "  +0x10 (world), or entry k of the arrays. Empty: no model (sights built in, fire modes, ammo).\n"
                "  A model is named by its hash: the transient zone named after it (mp_av_<model>_tr.ff,\n"
                "  mp_aw_<model>_tr.ff) in the zone's folder, else the hash packages', else xmodel_<hash>.\n";
            L.AttachmentNotes =
                "\nweapon_attachments.csv: each weapon with one attachment (every slot's list, weapon 0x58 + slot *\n"
                "0x10 {u32 count, list at 8}, slot and index as 0x640d390 reads them). weapon_loadouts.csv: the lines of\n"
                "loadouts.txt in this folder, each loadout. How the attachments combine (the code):\n"
                "- clip_size: the i32 at 8 of an attachment's block 0x3a8 when >= 0, else (int)(clip x (1 + sum(attachment\n"
                "  0x7f0 - 1))) (0x63f9fe0).\n"
                "- The animation package overrides, the modifier table and the ADS overrides are not read for this game.\n";
            return L;
        }();
        return L;
    }

    // The campaign's build: the same weapon (0x578, its slots and defaults as the multiplayer's), an
    // older definition (0x3da8), attachment (0xa10) and animation package (0x688, its times 0x1a
    // earlier). Each offset is read in the campaign's own exe (mwiii_sp_flat.exe), in the function that
    // stands for the multiplayer's: the same instructions but for the offsets
    const IwWeaponStats::Layout& MWIIIZone::CampaignStats()
    {
        static const IwWeaponStats::Layout L = [] {
            using F = IwWeaponStats::Field;
            constexpr auto Def = F::In::Def, Weapon = F::In::Weapon;
            IwWeaponStats::Layout L = MultiplayerStats();
            // slots 0x58 (0x5bbfad0), class 0x2ec (0x5bbff70), base package 0xb0 (0x5bc0960), fire time 0x270
            // (0x5baeef0, 0x288 under u8 0x3c89), burst 0x320 (0x5bbfdd0), fire type 0x318 (0x5bc0ca0), clip
            // (0x5baddb0), start ammo 0x524 (0x5bd7db0), max ammo 0x544 (0x5c870c0), ADS times (0x5ba6e50),
            // reload type 0x344 (0x5bb9650), explosion radius 0x195c, 0x19f4 (0x5ba4940) when u8 0x2669
            // (0x5ba4b89), sprint-out scale 0x284 (0x5b9ce90, 0x298 under u8 0x3c89)
            L.DefClass = 0x2ec, L.DefAnimPkg = 0xb0;
            L.FireTime = F(0x270, Def), L.BurstCount = F(0x320, Def), L.FireType = F(0x318, Def), L.ClipSize = F(0x4d8, Weapon),
            L.StartAmmo = F(0x524, Def), L.MaxAmmo = F(0x544, Def), L.AdsTime = F(0x4b8, Weapon), L.AdsOutTime = F(0x4bc, Weapon),
            L.ReloadType = F(0x344, Def), L.ExplosionRadius = F(0x195c, Def), L.ExplosionRadiusAlt = F(0x19f4, Def), L.ExplosionAlt = F(0x2669, Def),
            L.SprintOutScale = F(0x284, Def);
            // the damage records of 0x28 at D 0x100 (0x5bb7160, 0x5bba083: 0x178 in the other mode), the hit
            // multipliers at D 0x2690 (0x5bb55a0; 0x26e8 the next set)
            L.Damage = F(0x100, Def), L.Hit = F(0x2690, Def);
            // attachment: clip scale 0x7d8, override block 0x398 (0x5baddb0), explosion block 0x4a0 (0x5ba4940);
            // models counted at 0x170 (0x5bac4c0), at the multiplayer's places
            L.AttClipScale = 0x7d8, L.AttClipOverride = 0x398, L.AttExplosion = 0x4a0, L.AttModelCount = 0x170;
            // (reload_empty 0x5bd3930, reload 0x5bd5b10, start 0x5bd5a10, end 0x5bd3d10, sprint-outs 0x5bd7b40, 0x5bd8410)
            L.PkgReloadEmpty = 0x52, L.PkgReload = 0x54, L.PkgReloadStart = 0x6a, L.PkgReloadEnd = 0x92, L.PkgSprintOut = 0x288, L.PkgSuperSprintOut = 0x28a;
            L.Title = "Modern Warfare III (campaign) weapon stats";
            L.Columns =
                "\nThe campaign's weapons are in sp23\\global_sp_jup and its levels' zones, with their animation packages; the\n"
                "display names in the language's zones. A value its zone was not read for stays empty: export those zones\n"
                "into the same --out and the table is rebuilt from every facts file.\n\n"
                "Columns and units (RVAs of mwiii_sp_flat.exe, the campaign's exe). One set per weapon, its fields in the\n"
                "weapon (W) and its definition (D, behind weapon 0x20). Each is computed as the multiplayer's.\n"
                "- fire_time_ms: D 0x270 (0x5baeef0; 0x288 in some states). rpm = 60000 / fire_time_ms.\n"
                "- burst_count: D 0x320 (0x5bbfdd0). fire_type: D i32 0x318 (0x5bc0ca0): 0 auto, 2 burst, 5 beam, 1, 3, 4\n"
                "  semi-auto.\n"
                "- clip_size: W 0x4d8 (0x5baddb0). start_ammo: D 0x524 (0x5bd7db0). max_ammo: D 0x544 (0x5c870c0).\n"
                "- reload_ms, reload_empty_ms: the base animation package (D 0xb0, 0x5bc0960), u16 0x54 (0x5bd5b10) and 0x52\n"
                "  (0x5bd3930) of its time block, before attachments and perks; 0xffff is none (empty).\n"
                "- reload_type: D 0x344 (0x5bb9650). For 1 (per round): reload_start_ms (u16 0x6a, 0x5bd5a10) and\n"
                "  reload_end_ms (u16 0x92, 0x5bd3d10).\n"
                "- sprint_to_fire_ms = max(1, (int)(u16 0x288 x D 0x284)) (0x5bd7b40, 0x5b9ce90), super_sprint_to_fire_ms the\n"
                "  same with u16 0x28a (0x5bd8410).\n"
                "- ads_time_ms: W 0x4b8, ads_out_time_ms: W 0x4bc (0x5ba6e50).\n"
                "- explosion_radius_m: D 0x195c, or 0x19f4 when u8 D 0x2669 is set (0x5ba4940). Inches / 39.37. Empty when 0.\n"
                "- damage_max .. damage_min at range_*: D 0x100, the first record (0x5bb7160, 0x5bba083). Ranges in inches /\n"
                "  39.37, a range of 0 unused. The record at D 0x178 (the other mode) and the attachments' are not applied.\n"
                "- hit_*: 22 f32 at D 0x2690 (0x5bb55a0), by hit location. The set at 0x26e8 and the attachments' are not\n"
                "  applied.\n"
                "- Not proven (empty): muzzle velocity, movement scales and speeds, raise, drop and reload add times.\n";
            L.DefaultPartsNotes =
                "\nweapon_default_parts.csv: the parts a weapon is built with when no blueprint is chosen: one row per default\n"
                "attachment (W 0x2c0, 17 entries, 0x5bc0160), with that attachment's own models: the first of its xmodel arrays\n"
                "+0x180 (view) and +0x178 (world), u32 +0x170 entries (0x5bac4c0). Empty: no model.\n";
            L.AttachmentNotes =
                "\nweapon_attachments.csv: each weapon with one attachment (every slot's list, 0x5bbfad0).\n"
                "- clip_size: the i32 at 8 of an attachment's block 0x398 when >= 0, else (int)(clip x (1 + sum(attachment\n"
                "  0x7d8 - 1))) (0x5baddb0).\n"
                "- The animation package overrides, the modifier table and the ADS overrides are not read.\n";
            return L;
        }();
        return L;
    }

    // MapEnts' entities (map_ents, their pairs at 8, C2M's ModernWarfare5.ReadMapEnts): pair count u32
    // 0, key count u32 4, vector count u32 0xc, 4-byte pairs at 0x18, the keys' 64-bit hashes at 0x20,
    // vectors (3 floats) at 0x30, the string pool at 0x38. A pair is read as Black Ops 6's: {u16
    // offset, u8 low key bits << 4, u8 type << 4 | high key bits}; type 0 a string in the pool, 2 a
    // vector, 9 a new entity; the key an index into the hashes. A key is named by IwEntityKeys
    // (FNV-1a 64 of its text, acts' "fields" basis), else key_<hash>.
    std::vector<Maps::Entity> MWIIIZone::ReadEntities(Maps::MapScene& Scene)
    {
        const int64_t Ents = Root("map_ents");
        if (Ents < 0) return {};
        const auto& Img = Image();
        const int64_t G = Ents + 8;
        const uint32_t Count = At<uint32_t>(Img, G), Vectors = At<uint32_t>(Img, G + 0xc), PoolSize = At<uint32_t>(Img, G + 0x10);
        const int64_t Pairs = Off(PointerAt(G + 0x18)), Hashes = Off(PointerAt(G + 0x20)), Vecs = Off(PointerAt(G + 0x30)),
                      Pool = Off(PointerAt(G + 0x38));
        const uint32_t KeyCount = At<uint32_t>(Img, G + 4);
        if (Pairs < 0) return {};
        std::string Text = "{\n";
        for (uint32_t K = 0; K < Count; K++)
        {
            const int64_t P = Pairs + (int64_t)K * 4;
            const uint16_t Offset = At<uint16_t>(Img, P);
            const uint8_t Lo = At<uint8_t>(Img, P + 2), Hi = At<uint8_t>(Img, P + 3);
            const uint32_t Type = Hi >> 4, Index = (Lo >> 4) | (uint32_t)(Hi & 15) << 4;
            if (Type == 9)
            {
                Text += "}\n{\n";
                continue;
            }
            const uint64_t Hash = Hashes >= 0 && Index < KeyCount ? At<uint64_t>(Img, Hashes + Index * 8) : 0;
            const std::string Key = IwEntityKeys::Name(Hash, IwEntityKeys::Scheme::Fields);
            std::string Value;
            if (Type == 0 && Pool >= 0 && Offset < PoolSize)
                Value = StringAt(Live().Addr((uint64_t)(Pool + Offset)));
            else if (Type == 2 && Vecs >= 0 && Offset < Vectors)
                Value = std::format("{} {} {}", At<float>(Img, Vecs + Offset * 12), At<float>(Img, Vecs + Offset * 12 + 4),
                                    At<float>(Img, Vecs + Offset * 12 + 8));
            else
                continue;
            Text += "\"" + Key + "\" \"" + Value + "\"\n";
        }
        Text += "}\n";
        Scene.MapEnts = Text;

        std::vector<Maps::Entity> List;
        if (!Maps::ParseEntities(Text, List)) return {};
        return List;
    }

    // ---- the anim owners' facts (Games/IW/IwAnimOwners.h), keyed by the names' hashes ("#<hex>")
    std::string AnimKey(uint64_t Hash) { return std::format("#{:x}", Hash & HashMask); }

    // aianimset (0x68): the hash of the archetype it animates at 0, its states at 0x20 (u32 count
    // 0x28) of 0x78 {entries at 8 (u32 count 0x10) of 0x68 {the anims' hashes at 8 (u32 count
    // 0x10), u64 each}}. character (0x58): its hash at 0, then zone script string slots (u32): the
    // body at 0xc or 0x10, the head at 0x14 or 0x18, the archetype at 0x24 (the animtree at 0x50),
    // their text encrypted; a byte the cipher table does not know is put right against the zone's
    // set and model hashes (IwAnimOwners::Repaired)
    IwAnimOwners::Facts MWIIIZone::AnimOwnerFacts() const
    {
        IwAnimOwners::Facts F;
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();
        const auto Inside = [Size](int64_t Pos, uint64_t Count, int64_t Stride) {
            return Pos >= 0 && Count < (1u << 20) && Pos + (int64_t)Count * Stride <= Size;
        };
        std::unordered_set<uint64_t> SetHashes, ModelHashes;
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0) continue;
            if (OwnerIs(I, "xmodel")) ModelHashes.insert(At<uint64_t>(Img, I.Pos) & HashMask);
            if (!OwnerIs(I, "aianimset")) continue;
            const uint64_t Hash = At<uint64_t>(Img, I.Pos) & HashMask;
            SetHashes.insert(Hash);
            IwAnimOwners::Set S{ AnimKey(Hash), "aianimset " + CoDAssets::GetHashedName("aianimset", Hash), {} };
            const int64_t States = Off(PointerAt(I.Pos + 0x20));
            const uint32_t StateCount = At<uint32_t>(Img, I.Pos + 0x28);
            for (uint32_t K = 0; Inside(States, StateCount, 0x78) && K < StateCount; K++)
            {
                const int64_t State = States + (int64_t)K * 0x78, Entries = Off(PointerAt(State + 8));
                const uint32_t EntryCount = At<uint32_t>(Img, State + 0x10);
                for (uint32_t E = 0; Inside(Entries, EntryCount, 0x68) && E < EntryCount; E++)
                {
                    const int64_t Entry = Entries + (int64_t)E * 0x68, Hashes = Off(PointerAt(Entry + 8));
                    const uint32_t Count = At<uint32_t>(Img, Entry + 0x10);
                    for (uint32_t A = 0; Inside(Hashes, Count, 8) && A < Count; A++)
                        if (const uint64_t H = At<uint64_t>(Img, Hashes + (int64_t)A * 8) & HashMask) S.Anims.push_back(AnimKey(H));
                }
            }
            if (!S.Anims.empty()) F.Sets.push_back(std::move(S));
        }
        const auto Text = [this](uint32_t Slot) { return Slot > 0 && Slot < Slots.size() ? Slots[Slot] : std::string(); };
        const auto IsSet = [&](const std::string& N) { return SetHashes.count(IwctxReaders::AssetHash(N) & HashMask) != 0; };
        const auto IsModel = [&](const std::string& N) { return ModelHashes.count(IwctxReaders::AssetHash(N) & HashMask) != 0; };
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "character")) continue;
            IwAnimOwners::Character C;
            C.Name = IwAnimOwners::Repaired(Text(At<uint32_t>(Img, I.Pos + 0x24)), IsSet);
            if (!IwAnimOwners::Plain(C.Name)) continue;
            C.Archetype = AnimKey(IwctxReaders::AssetHash(C.Name));
            C.Source = "character " + CoDAssets::GetHashedName("character", At<uint64_t>(Img, I.Pos));
            for (const int64_t At2 : { 0xc, 0x14 })
            {
                std::string M = Text(At<uint32_t>(Img, I.Pos + At2));
                if (M.empty()) M = Text(At<uint32_t>(Img, I.Pos + At2 + 4));
                M = IwAnimOwners::Repaired(M, IsModel);
                if (!IwAnimOwners::Plain(M) || M == "tag_origin") break;   // no body: none of it
                if (std::find(C.Models.begin(), C.Models.end(), M) == C.Models.end()) C.Models.push_back(Strings::Replace(M, "::", "_"));
            }
            if (!C.Models.empty()) F.Characters.push_back(std::move(C));
        }
        return F;
    }

    // "mwiii" the multiplayer zones (cod23\*.ff), "mwiii_sp" the campaign's (sp23\*.ff: another
    // build, the mwiii_sp profile)
    class ModernWarfare3Game final : public MWIIIFamily::Game
    {
    public:
        explicit ModernWarfare3Game(bool IsCampaign) : Game(Multiplayer(), Campaign(), IsCampaign) {}
        // an asset named since the install index was built: the hash name it keeps (IwctxReaders)
        std::vector<std::string> IndexAliases(DiskGame::Kind K, const std::string& Name) const override
        {
            return IwctxReaders::HashedAliases(K, Name);
        }
        // the char_heads and char_pieces settings (its zones' CharacterHeads, WornPieces)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads, DiskGame::CharacterPieces };
            return Own;
        }

        bool ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override
        {
            if (!IDiskGame::ListZones(Install, Options, Names, Error)) return false;
            const char* Folder = S.Folder;
            std::erase_if(Names, [Folder](const std::string& N) { return Strings::ToLower(N).rfind(Folder, 0) != 0; });
            if (Names.empty()) Error = std::string("no ") + Folder + " fast file in " + Install;
            return !Names.empty();
        }
        bool MayWearCamo(const std::string& Model) const override { return !S.Campaign && IwCamoBook::WeaponModel(Model); }
        // (its camos kept beside the index behind the GUI, IwCamoBook)
        bool CamosKept(const DiskGame::ExportOptions& Options) const override { return S.Campaign || IwCamoBook::Kept(*this, Options); }
        void KeepCamos(const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel) const override
        {
            if (!S.Campaign) IwCamoBook::Keep(*this, Options, Step, Cancel);
        }

        // the zones holding camos (cod23\global_shared_mp 1 240 of 1 337, ingame_mp/bm/br/ob, ww_global_shared_mp,
        // global_stream_mp, code_post_gfx and two maps' *_gw* zones), which an index of before them reads again
        int SideVersion(Kind K) const override { return K == Kind::Camo ? 3 : IDiskGame::SideVersion(K); }   // (3: the camos' names; 2 another exe's without them)
        bool IndexRereads(Kind K, const std::string& Zone) const override
        {
            if (K != Kind::Camo) return Game::IndexRereads(K, Zone);
            const std::string S = ExportNaming::Lower(std::filesystem::path(Zone).stem().string());
            return S == "code_post_gfx" || S.find("global_s") != std::string::npos || S.rfind("ingame_", 0) == 0 ||
                   (S.rfind("mp_", 0) == 0 && S.find("_gw") != std::string::npos);
        }

        // the anims' archetypes (aianimset) and the characters playing them (multiplayer only), every
        // zone of the run's joined: an anim is named by its hash's key whatever name it got
        std::vector<std::string> AnimOwnerDocuments() const override
        {
            return S.Campaign ? std::vector<std::string>{} : std::vector<std::string>{ IwAnimOwners::DocumentName };
        }
        void AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            const auto Key = [](const std::string& Anim) {
                uint64_t H = 0;
                const std::string Lower = Strings::ToLower(Anim);
                if (Lower.rfind("xanim_", 0) == 0 && Lower.size() > 6 &&
                    std::from_chars(Lower.data() + 6, Lower.data() + Lower.size(), H, 16).ptr == Lower.data() + Lower.size())
                    return AnimKey(H);
                return AnimKey(IwctxReaders::AssetHash(Anim));
            };
            IwAnimOwners::Fill(*this, Options, Zones, nullptr, Key, Out);
        }

    protected:
        std::unique_ptr<MWIIIFamily::FamilyZone> MakeZone(const std::string& Path, const Spec& Build) const override
        {
            return std::make_unique<MWIIIZone>(Path, Build);
        }
    };

    const ModernWarfare3Game Game(false), CampaignGame(true);
    const DiskGame::Registration Registered(Game), RegisteredCampaign(CampaignGame);
}
