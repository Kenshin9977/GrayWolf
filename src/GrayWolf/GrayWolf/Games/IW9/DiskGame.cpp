#include "stdafx.h"

// Modern Warfare II (2022) on the disk template: the family it makes with Modern Warfare III
// (Games/MWIII/MWIIIFamily.h), its two builds (profiles iw9, iw9_sp) and what it alone has, served to
// the live readers (GameModernWarfare5.cpp), streamed data from the install's .xsub packages. Steam's
// copy (app 3595230, the DMZ beta): multiplayer and DMZ, every .ff/.fp/.xsub at the folder's root, no
// campaign. The Xbox app's copy (38985CA0.MWIIGame): the same zone build, multiplayer, co-op and DMZ at
// its root; the campaign in sp22\ ("mwii_sp"), another build, read by its own tables.

#include "CoDAssets.h"
#include "DiskGame.h"
#include "ExportWriters.h"
#include "GameModernWarfare5.h"
#include "GameModernWarfare5Structures.h"
#include "VfxLayout.h"
#include "MapLive.h"
#include "ScriptExport.h"
#include "Strings.h"
#include "WraithNameIndex.h"

#include "Games/IW/IwCamoBook.h"
#include "Games/IW/IwCamoItems.h"
#include "Games/IW/IwCamoLayers.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwEntityKeys.h"
#include "Games/MWIII/MWIIICamo.h"
#include "Games/MWIII/MWIIIFamily.h"

#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>

#include <nlohmann/json.hpp>

namespace
{
    namespace fs = std::filesystem;

    using DiskGame::Context;
    using DiskGame::Kind;
    using DiskGame::Totals;
    using MWIIIFamily::Spec;

    // the Xbox app's copy keeps the campaign's zones in this folder; they are another build's
    // (sp22-cod.exe: an xmodel or a hwconfig of the multiplayer's tables runs past the zone's end),
    // read by the profile of that build's own tables
    constexpr const char* CampaignFolder = "sp22";
    constexpr const char* CampaignProfile = "iw9_sp";

    const Spec& Multiplayer()
    {
        static const Spec Build = [] {
            Spec S;
            S.Id = "mwii", S.Title = "Call of Duty: Modern Warfare II (2022)", S.Engine = "IW9", S.Aliases = { "iw9", "mw2022" };
            S.Profile = "iw9", S.Exe = "cod22-cod.exe";
            S.Read = { &MWIIIFamily::SetupOnce<&GameModernWarfare5::PerformInitialSetup>, &GameModernWarfare5::ReadXMaterial, &GameModernWarfare5::LoadXImage };
            // XModel (0x180, MW5XModel)
            S.ModelBones = 0xb8, S.ModelLods = 0x100;
            // GfxImage (0x48, MW5GfxImage)
            S.ImagePrimed = 0x38, S.ImagePixels = 0x40;
            // Material (0x60, MW5XMaterial)
            S.MatImageCount = 0x18, S.MatTechset = 0x28, S.MatImages = 0x30, S.MatFlags = 0xc, S.MatRowCount = 0x19, S.MatRows = 0x38, S.CamoWord = MWIIICamo::ModernWarfareII;
            S.SkyImage = 70, S.SkyLook = 79;
            // xanim (0xd8, MW5XAnim), vfx (0x80): the name at 8
            S.AnimFields = 8, S.AnimFxNames = true;
            S.SoundOpus = MW5SoundOpus;
            S.VfxLayout = []() -> const Vfx::Layout& { return IW9::VfxLayout(false); };
            S.FxEmitters = 0x10;   // (count i32 0x1c)
            // GfxWorld (gfx_map, 0x5f58); a surface 32 bytes
            S.Level.Surfaces = 0x80, S.Level.SurfArray = 0x68, S.Level.SurfMaterials = 0x90, S.Level.SurfData = 0xa0, S.Level.SurfSize = 32;
            S.Level.DtXyz = 36, S.Level.DtNormals = 40, S.Level.DtColors = 48, S.Level.DtUvs = 52;
            S.Level.Statics = 0x1d0, S.Level.Splines = &IwSplines::ModernWarfareII();
            S.Level.TrLightmap = 0x48, S.Level.TrVolumes = 0x78;
            S.Level.ClipShapeList = 0xc0, S.Level.ClipShapeListSize = 0xb8;
            // com_map: count u32 0x6c, 0xc0-byte records at 0x70 (C2M's MW5ComPrimaryLight)
            auto& Lights = S.Level.Lights;
            Lights.Count = 0x6c, Lights.Array = 0x70, Lights.Size = 0xc0, Lights.TypeAt = 0;
            Lights.Color = 24, Lights.Dir = 36, Lights.Origin = 60, Lights.Radius = 72, Lights.CosHalfFov = 100;
            return S;
        }();
        return Build;
    }

    // The campaign's build (sp22-cod.exe, the iw9_sp tables): an older XModel (0x170) and material (0x78,
    // its name at 8)
    const Spec& Campaign()
    {
        static const Spec Build = [] {
            Spec S = Multiplayer();
            S.Id = "mwii_sp", S.Title = "Call of Duty: Modern Warfare II (2022) (campaign)", S.Aliases = { "iw9_sp", "mw2022_sp" };
            S.Campaign = true, S.Folder = CampaignFolder, S.Profile = CampaignProfile;
            // (the Xbox app's exes are not readable: no published table found by them, the table is
            // rebuilt from the zones)
            S.Exe = "sp22/sp22-cod.exe";
            S.ModelBones = 0xb0, S.ModelLods = 0xf8;
            S.MatImageCount = 0x20, S.MatTechset = 0x30, S.MatImages = 0x38, S.MatFlags = -1;
            S.VfxLayout = []() -> const Vfx::Layout& { return IW9::VfxLayout(true); };
            // its GfxWorldDpvsStatic 8 bytes longer before the models, col_map's shape list 8 bytes earlier, a
            // light's record 0xb8 (its lightdef at 0xb0 as the multiplayer's, 8 bytes fewer after)
            // (its transient zone's record is 8 bytes shorter: an empty field before the models' light boxes is missing)
            S.Level.TrVolumes = 0x70;
            S.Level.StaticShift = 8, S.Level.ClipShapeList = 0xb8, S.Level.ClipShapeListSize = 0xb0, S.Level.Lights.Size = 0xb8;
            return S;
        }();
        return Build;
    }

    class IW9Zone final : public MWIIIFamily::FamilyZone
    {
    public:
        IW9Zone(const std::string& Path, const Spec& Build) : FamilyZone(Path, Build)
        {
            // scriptfile (0x28) {hash, compressed size 8, size 0xc, bytecode size 0x10, buffer 0x18, bytecode
            // 0x20}: an IW .gscbin (Modern Warfare 2019's, its name a hash), gsc-tool's iw9
            ExportsScriptFiles(Scripts::GscToolBin("iw9"));
            // the weapon assets: struct dumps by offset (a weapon's and an attachment's name at 8)
            ExportsStructDumps(Kind::Weapons,
                               { { "weapon", 8 }, { "attachment", 8 }, { "weaponaccuracy" }, { "weapontrigger" }, { "animpkg" }, { "suit" } },
                               [this](const std::string& Raw) { return Decrypted(Raw); });
            // scriptbundle (0x30): a tree of its own (ExportBundles)
            Exports(Kind::ScriptBundles, [this](const Context& C, Totals& T) { ExportBundles(C, T); });
            ExportsFamilyMaterials();
            // camo: Modern Warfare III's (0x1d0), field for field (on the 380 of global_shared_mp, global_stream_mp and
            // code_post_gfx: the images held are those its flags name, the matrix is its rotation's)
            if (S.Campaign) return;
            CamoLayout L;
            L.ImagesFrom = 0x10, L.ImagesTo = 0x78;
            L.Assets = { { "vfx", 0x1a0 }, { "vfx2", 0x1c0 }, { "materialanimation", 0x1c8 } };
            L.Extra = [this](int64_t Camo, nlohmann::ordered_json& Out) {
                const auto To = [this](int64_t Field) { return Off(PointerAt(Field)); };
                IwCamoLayers::Describe(Image(), Camo, IwCamoLayers::ModernWarfareIII(), To, Out);
                MWIIICamo::Grids(Image(), Camo, To, Out);
            };
            L.HashName = [](const std::string& Type, uint64_t Hash) {
                return CoDAssets::GetHashedName(Type == "image" ? "ximage" : Type == "vfx2" ? "vfx" : Type.c_str(), Hash & MWIIIFamily::HashMask);
            };
            L.Describe = [this](const std::map<uint64_t, std::string>& Camos, std::map<uint64_t, nlohmann::ordered_json>& Out) {
                const auto Index = Owner != nullptr && !Install.empty() ? DiskGame::ZoneIndex::Kept(*Owner, Options, Install) : nullptr;
                IwCamoItems::Describe(Camos, CamoItems(), MWIIIFamily::HashMask, nullptr, Index.get(), Out);
            };
            L.ItemAt = [this](int64_t Camo) { return IwCamoItems::PlaceOf(CamoItems(), At<uint64_t>(Image(), Camo) & MWIIIFamily::HashMask); };
            ExportsCamos(std::move(L));
        }

    protected:
        // a weapon's camos (the multiplayer's)
        IwCamoBook::Camos Wearable() { return { *this, Owner, Options, Install, MWIIICamo::Wears() }; }
        std::shared_ptr<const Materials::ICamo> CamoNamed(const std::string& Name) override { return S.Campaign ? nullptr : Wearable().Named(Name); }
        std::vector<CamoChoice> CamosOf(const std::string& Model) override
        {
            std::vector<CamoChoice> Out;
            if (!S.Campaign) WithMaterialsElsewhere([&] { Out = Wearable().Of(Model, MaterialsOf(Model)); });
            return Out;
        }

        // a camo no index names: by its camo item's ref, the name the game hashes
        std::string AssetName(Kind K, int64_t Pos) const override
        {
            if (K != Kind::Camo) return FamilyZone::AssetName(K, Pos);
            const uint64_t Id = At<uint64_t>(Image(), Pos) & MWIIIFamily::HashMask;
            const std::string Name = CoDAssets::GetHashedName("camo", Id);
            if (Name.rfind("camo_", 0) != 0) return Name;
            const auto It = CamoItems().find(Id);
            return It != CamoItems().end() ? It->second.Ref : Name;
        }
        // its camos' display names, their weapons' and unlocks' texts, in its language zone
        void Labels(std::vector<LabelAsk>& Out) const override
        {
            const auto& Items = CamoItems();
            const std::string Stem = fs::path(FastFilePath()).stem().string();
            const auto NameOf = [](uint64_t H) {
                const auto Found = CoDAssets::AssetNameCache.NameDatabase.find(H & MWIIIFamily::HashMask);
                return Found != CoDAssets::AssetNameCache.NameDatabase.end() ? Found->second : std::format("localize_{:x}", H & MWIIIFamily::HashMask);
            };
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "camo")) continue;
                const auto It = Items.find(At<uint64_t>(Image(), I.Pos) & MWIIIFamily::HashMask);
                if (It == Items.end())
                {
                    const std::string Name = AssetName(Kind::Camo, I.Pos);
                    std::vector<std::string> Keys;
                    for (const auto& K : MWIIICamo::NameKeys(Name)) Keys.push_back(NameOf(Localized(K)));
                    Out.push_back({ { Kind::Camo, Name }, "name", std::move(Keys), MWIIICamo::NameZones() });
                    continue;
                }
                IwCamoItems::Asks({ Kind::Camo, AssetName(Kind::Camo, I.Pos) }, It->second, Stem, NameOf,
                                  [&](const std::string& W) { return IwCamoItems::WeaponKeys(W, Localized, NameOf); }, Out);
            }
        }
        // Plain u16 triples in the transient zone's index buffer (0x168: index count u32 0x1c, u16 indices
        // 0x30) from the surface's first index u32 4
        bool SurfaceFaces(int64_t TrZone, int64_t Surface, std::vector<MWIIIFamily::Face>& Out) const override
        {
            const auto& Img = Image();
            const int64_t Indices = Off(PointerAt(TrZone + 0x30));
            const uint32_t Count = At<uint32_t>(Img, TrZone + 0x1c), First = At<uint32_t>(Img, Surface + 4);
            if (Indices < 0 || (uint64_t)First + Out.size() * 3 > (uint64_t)Count + 1) return false;
            for (size_t T = 0; T < Out.size(); T++)
                for (size_t K = 0; K < 3; K++) Out[T][K] = At<uint16_t>(Img, Indices + ((int64_t)First + (int64_t)(T * 3 + K)) * 2);
            return true;
        }
        // map_ents' pairs at 8
        std::vector<Maps::Entity> ReadEntities(Maps::MapScene& Scene) override
        {
            std::vector<IwctxReaders::MapEntity> Ents;
            if (const int64_t E = Root("map_ents"); E >= 0)
                IwctxReaders::EntityPairs(Image(), E + 8, [this](uint64_t A) { return Off(A); }, [this](int64_t P) { return PointerAt(P); }, Ents,
                                          IwEntityKeys::Scheme::Fields);
            Scene.MapEnts += IwctxReaders::EntityText(Ents);
            std::vector<Maps::Entity> Out;
            for (const auto& E : Ents) Out.emplace_back(E.begin(), E.end());
            return Out;
        }

    private:
        static uint64_t Fnv(const std::string& S)
        {
            uint64_t H = 0xCBF29CE484222325ull;
            for (const char C : S) H = (H ^ (uint8_t)(C >= 'A' && C <= 'Z' ? C + 0x20 : C)) * 0x100000001B3ull;
            return H;
        }
        // a localize entry's hash: its key's asset hash (15 of 15 camo names of eng_global_shared_mp)
        static uint64_t Localized(const std::string& Key) { return IwctxReaders::AssetHash(Key) & MWIIIFamily::HashMask; }

        // The zone's camo items by camo hash: the bundles (ExportBundles' scriptbundle) whose "ref" is a camo's name,
        // with its "name" and "unlockstring" (localize keys, as text) and its "weaponref"
        const std::map<uint64_t, IwCamoItems::Item>& CamoItems() const
        {
            const std::lock_guard<std::mutex> G(CamoItemsLock);
            if (CamoItemsRead) return *CamoItemsRead;
            CamoItemsRead.emplace();
            std::set<uint64_t> Ids;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "camo")) Ids.insert(At<uint64_t>(Image(), I.Pos) & MWIIIFamily::HashMask);
            if (Ids.empty()) return *CamoItemsRead;
            const auto& Img = Image();
            static const uint64_t Unlock = Fnv("unlockstring"), WeaponRef = Fnv("weaponref");
            std::vector<BundleItem> Bundles;
            for (const auto& I : Walk().Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, "scriptbundle")) continue;
                const uint32_t Count = At<uint32_t>(Img, I.Pos + 0x20);
                const int64_t Entries = Off(PointerAt(I.Pos + 0x28)), Texts = Off(PointerAt(I.Pos + 0x18)), Size = At<int32_t>(Img, I.Pos + 0x10);
                if (Entries < 0 || Texts < 0 || Size <= 0 || Entries + (int64_t)Count * 0x30 > (int64_t)Img.size() || Texts + Size > (int64_t)Img.size()) continue;
                BundleItem B;
                B.Pos = I.Pos;
                for (uint32_t K = 0; K < Count; K++)
                {
                    const int64_t P = Entries + (int64_t)K * 0x30;
                    const uint8_t Type = At<uint8_t>(Img, P + 0x10);
                    const uint32_t From = At<uint32_t>(Img, P + 0x18);
                    if ((Type != 4 && Type != 5) || From >= (uint32_t)Size) continue;
                    std::string V;
                    for (int64_t C = Texts + From; C < Texts + Size && Img[(size_t)C] != 0; C++) V.push_back((char)Img[(size_t)C]);
                    const uint64_t Key = At<uint64_t>(Img, P);
                    if (Type == 4) B.Hashes[Key] = Localized(V);
                    else if (Key != WeaponRef || (Fnv(V) != Fnv("none") && V != "unknown")) B.Strings[Key] = V;
                    if (Type == 4 && Key == Unlock && !V.empty()) B.Labels.push_back({ Localized(V), {} });
                }
                if (!B.Strings.count(IwCamoItems::RefKey())) continue;
                B.Bundle = std::format("{:016x}", At<uint64_t>(Img, I.Pos) & 0x7FFFFFFFFFFFFFFFull);
                Bundles.push_back(std::move(B));
            }
            *CamoItemsRead = IwCamoItems::Find(Bundles, Ids, [](const std::string& N) { return IwctxReaders::AssetHash(N) & MWIIIFamily::HashMask; });
            const_cast<IW9Zone*>(this)->Counter("camo_items") += CamoItemsRead->size();
            return *CamoItemsRead;
        }
        mutable std::optional<std::map<uint64_t, IwCamoItems::Item>> CamoItemsRead;
        mutable std::mutex CamoItemsLock;

        // scriptbundle (0x30): its hash 0, its settings type's 8, then {i32 size 0x10, its strings
        // 0x18 (each NUL-ended), u32 count 0x20, entries 0x28}. An entry (0x30): its key's FNV-1a 64
        // 0, a second hash of it 8, its value 0x10. A value (0x20, 0x7e1acc0): a type byte 0, the
        // value at 8: 1 a bool, 2 an int, 3 a float, 4 a localized string and 5 a string (an offset
        // into the bundle's strings), 6 a table {u32 count, entries}, 7 an array {u32 count, 0x20-byte
        // values}, 10 to 13 hashes (12 an asset's); measured over code_post_gfx's 717 bundles
        void ExportBundles(const Context& C, Totals& T)
        {
            using Json = nlohmann::ordered_json;
            constexpr uint64_t IdBits = 0x7FFFFFFFFFFFFFFFull;
            auto& Kt = T.Kinds[Kind::ScriptBundles];
            const auto& Img = Image();
            const auto In = [&](int64_t P, int64_t N) { return P >= 0 && N >= 0 && P + N <= (int64_t)Img.size(); };
            const auto Hex = [](uint64_t H) { return std::format("{:016x}", H); };
            size_t Fields = 0, KeysNamed = 0;
            const fs::path Dir = fs::path(C.KindDir(Kind::ScriptBundles)) / ExportNaming::SafeFileName(Name());
            for (const auto& I : Walk().Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, "scriptbundle")) continue;
                const uint64_t Id = At<uint64_t>(Img, I.Pos) & IdBits, Ty = At<uint64_t>(Img, I.Pos + 8) & IdBits;
                const std::string BundleName = KnownHash(Id);
                if (!C.Wants(Kind::ScriptBundles, BundleName.empty() ? Hex(Id) : BundleName)) continue;
                Kt.Seen++;
                const int32_t StrSize = At<int32_t>(Img, I.Pos + 0x10);
                const int64_t Strs = Off(PointerAt(I.Pos + 0x18));
                const auto Text = [&](uint64_t Offset) -> Json {
                    if (Strs < 0 || StrSize <= 0 || Offset >= (uint64_t)StrSize || !In(Strs, StrSize)) return nullptr;
                    const char* B = (const char*)Img.data() + Strs + Offset;
                    return std::string(B, strnlen(B, (size_t)StrSize - (size_t)Offset));
                };
                std::function<Json(int64_t, uint32_t, int)> Table;
                std::function<Json(int64_t, int, Json&)> Value = [&](int64_t P, int Depth, Json& Field) -> Json {
                    const uint8_t Code = At<uint8_t>(Img, P);
                    const uint64_t U = At<uint64_t>(Img, P + 8);
                    switch (Code)
                    {
                    case 1: Field["type"] = "bool"; return At<uint32_t>(Img, P + 8) != 0;
                    case 2: Field["type"] = "int"; return At<int32_t>(Img, P + 8);
                    case 3: Field["type"] = "float"; return ExportNaming::Shortest(At<float>(Img, P + 8));
                    case 4: Field["type"] = "localize"; return Text(U & 0xffffffff);
                    case 5: Field["type"] = "string"; return Text(U & 0xffffffff);
                    case 6:
                    {
                        Field["type"] = "struct";
                        const uint32_t N = At<uint32_t>(Img, P + 8);
                        const int64_t E = Off(PointerAt(P + 0x10));
                        return Depth > 32 || !In(E, (int64_t)N * 0x30) ? Json::array() : Table(E, N, Depth + 1);
                    }
                    case 7:
                    {
                        Field["type"] = "array";
                        Json Items = Json::array();
                        const uint32_t N = At<uint32_t>(Img, P + 8);
                        const int64_t E = Off(PointerAt(P + 0x10));
                        if (Depth > 32 || N > 0x10000 || !In(E, (int64_t)N * 0x20)) return Items;
                        for (uint32_t J = 0; J < N; J++)
                        {
                            Json Elem;
                            Json V = Value(E + (int64_t)J * 0x20, Depth + 1, Elem);
                            if (Elem.contains("type") && Elem["type"] != "struct" && Elem["type"] != "array" && !Field.contains("element_type"))
                                Field["element_type"] = Elem["type"];
                            Items.push_back(std::move(V));
                        }
                        return Items;
                    }
                    case 10:
                    case 11:
                    case 12:
                    case 13:
                    {
                        Field["type"] = Code == 12 ? "asset" : "hash";
                        const uint64_t H = Code == 11 ? At<uint32_t>(Img, P + 8) : Code == 12 ? U & IdBits : U;
                        if (H == 0) return nullptr;
                        Field["value_hash"] = Hex(H);
                        const std::string N = KnownHash(H);
                        return N.empty() ? Json(Hex(H)) : Json(N);
                    }
                    default: Field["type"] = std::format("raw{}", Code); return Hex(U);
                    }
                };
                Table = [&](int64_t E, uint32_t N, int Depth) -> Json {
                    Json Out = Json::array();
                    for (uint32_t K = 0; K < N && K < 0x10000; K++)
                    {
                        const int64_t P = E + (int64_t)K * 0x30;
                        const uint64_t Key = At<uint64_t>(Img, P);
                        const std::string KeyName = KnownHash(Key);
                        Fields++;
                        if (!KeyName.empty()) KeysNamed++;
                        Json F;
                        F["key"] = KeyName.empty() ? Hex(Key) : KeyName;
                        F["key_hash"] = Hex(Key);
                        Json Extra = Json::object();
                        Json V = Value(P + 0x10, Depth, Extra);
                        F["type"] = Extra["type"];
                        if (Extra.contains("element_type")) F["element_type"] = Extra["element_type"];
                        F["value"] = std::move(V);
                        if (Extra.contains("value_hash")) F["value_hash"] = Extra["value_hash"];
                        Out.push_back(std::move(F));
                    }
                    return Out;
                };
                Json B;
                B["id"] = Hex(Id);
                B["name"] = BundleName;
                B["type"] = Hex(Ty);
                const std::string TypeName = KnownHash(Ty);
                B["type_name"] = TypeName.empty() ? Json(nullptr) : Json(TypeName);
                const uint32_t Count = At<uint32_t>(Img, I.Pos + 0x20);
                const int64_t Entries = Off(PointerAt(I.Pos + 0x28));
                B["fields"] = In(Entries, (int64_t)Count * 0x30) ? Table(Entries, Count, 0) : Json::array();
                const std::string S = B.dump(1, '\t', false, nlohmann::json::error_handler_t::replace) + "\n";
                const fs::path File = Dir / (ExportNaming::SafeFileName(BundleName.empty() ? Hex(Id) : BundleName) + ".json");
                const std::string What = BundleName.empty() ? Hex(Id) : BundleName;
                if (!ExportWriters::WriteBytes(File, (const uint8_t*)S.data(), S.size()))
                {
                    T.Fail(Name(), Kind::ScriptBundles, What, "write failed");
                    continue;
                }
                Kt.Written++;
                T.Index(Kind::ScriptBundles, Hex(Id), Hex(Ty), TypeName, Name(), BundleName, File.string());
            }
            Counter("bundle_fields") += Fields;
            Counter("bundle_keys_named") += KeysNamed;
        }
    };

    // A zone of the campaign: one in a folder named sp22 (the Xbox app's copy keeps the campaign there)
    bool InCampaignFolder(const fs::path& P) { return Strings::ToLower(P.filename().string()) == CampaignFolder; }

    // "mwii" the multiplayer, co-op and DMZ zones at the install's root (Steam's beta copy, the Xbox
    // app's full game: the same zone build), "mwii_sp" the campaign's (sp22\*.ff, the Xbox app's
    // copy only: another build, its own profile iw9_sp). A zone under sp22\ reads as the campaign's.
    class ModernWarfare2Game final : public MWIIIFamily::Game
    {
    public:
        explicit ModernWarfare2Game(bool IsCampaign) : Game(Multiplayer(), Campaign(), IsCampaign) {}

        // the campaign's zones (sp22\, or every one when the install given is that folder), else the
        // others
        bool ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override
        {
            if (S.Campaign && !CampaignReadable(Error)) return false;
            if (!IDiskGame::ListZones(Install, Options, Names, Error)) return false;
            const bool Given = InCampaignFolder(fs::path(Install).lexically_normal());
            std::erase_if(Names, [&](const std::string& N) {
                const fs::path P(N);
                const bool Sp = Given || (P.has_parent_path() && InCampaignFolder(*P.begin()));
                return Sp != S.Campaign;
            });
            if (Names.empty())
                Error = S.Campaign ? std::string("no campaign zone (") + CampaignFolder + "\\*.ff) in " + Install + ": only the Xbox app's copy has it"
                                 : "no multiplayer zone in " + Install + " (its campaign: --game mwii_sp)";
            return !Names.empty();
        }

        bool MayWearCamo(const std::string& Model) const override { return !S.Campaign && IwCamoBook::WeaponModel(Model); }
        // (its camos kept beside the index behind the GUI, IwCamoBook)
        bool CamosKept(const DiskGame::ExportOptions& Options) const override { return S.Campaign || IwCamoBook::Kept(*this, Options); }
        void KeepCamos(const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel) const override
        {
            if (!S.Campaign) IwCamoBook::Keep(*this, Options, Step, Cancel);
        }

        // the zones that may hold camos (global_shared_mp 377; as Modern Warfare III's), which an index of before them
        // reads again; and the maps' own zones (mp_*, not their _tr parts): Steam's mp_delta 43, mp_saba2 26,
        // mp_sealion 14 of 547 in a full build (11 such zones, 0.7 GB)
        // (4: the camos' labels without the texts the rebuilt string cipher may have wrong, StringCipher::Trusted; 3 with
        // them; 2 another exe's without the camos)
        int SideVersion(Kind K) const override { return K == Kind::Camo ? 4 : IDiskGame::SideVersion(K); }
        bool IndexRereads(Kind K, const std::string& Zone) const override
        {
            if (K != Kind::Camo) return MWIIIFamily::Game::IndexRereads(K, Zone);   // (the films: the zones that may hold them)
            const std::string Stem = ExportNaming::Lower(fs::path(Zone).stem().string());
            return !S.Campaign && (Stem == "code_post_gfx" || Stem.find("global_s") != std::string::npos || Stem.rfind("ingame_", 0) == 0 ||
                                   (Stem.rfind("mp_", 0) == 0 && !Stem.ends_with("_tr")));
        }

        // a folder given: the zones ListZones keeps there (the Xbox app's Content folder holds the
        // campaign's sp22\ beside the multiplayer's), else as every game
        bool Zones(const std::string& Input, const DiskGame::ExportOptions& Options, std::vector<std::string>& Out, std::string& Error) const override
        {
            std::error_code Ec;
            if (!fs::is_directory(Input, Ec)) return IDiskGame::Zones(Input, Options, Out, Error);
            std::vector<std::string> Names;
            if (!ListZones(Input, Options, Names, Error)) return false;
            for (const auto& N : Names) Out.push_back((fs::path(Input) / N).string());
            return true;
        }

    protected:
        std::unique_ptr<MWIIIFamily::FamilyZone> MakeZone(const std::string& Path, const Spec& Build) const override
        {
            return std::make_unique<IW9Zone>(Path, Build);
        }
        // Whether the campaign's tables are beside the exe; else Error says why its zones are not read
        // (never the multiplayer's tables instead: they read its zones wrong)
        bool CampaignReadable(std::string& Error) const override
        {
            std::string Why;
            if (ExportWriters::ZoneProfile(CampaignProfile, Why) != nullptr) return true;
            Error = std::string("Modern Warfare II's campaign (sp22) is another build of the game than its multiplayer, read by its "
                                "own tables (zonekit profile ") +
                    CampaignProfile + "), not found beside GrayWolf: " + Why;
            return false;
        }
    };

    const ModernWarfare2Game Game(false), CampaignGame(true);
    const DiskGame::Registration Registered(Game), RegisteredCampaign(CampaignGame);
}
