#include "stdafx.h"

// Modern Warfare II (2022) on the disk template: a ZonekitZone (profile iw9) served to the live
// readers (GameModernWarfare5.cpp), streamed data from the install's .xsub packages. Steam's copy
// (app 3595230, the DMZ beta): multiplayer and DMZ, every .ff/.fp/.xsub at the folder's root, no
// campaign. The Xbox app's copy (38985CA0.MWIIGame): the same zone build, multiplayer, co-op and
// DMZ at its root; the campaign in sp22\ ("mwii_sp"), another build, read by its own tables.
// Written after Modern Warfare III's adapter (Games/MWIII/DiskGame.cpp), its layouts from the iw9
// tables.

#include "Games/Common/Adm3.h"
#include "Games/Common/ImpulseResponse.h"
#include "Games/Common/HavokTagfile.h"
#include "Games/Common/MeshDecode.h"

#include "CoDAssets.h"
#include "DiskGame.h"
#include "ExportWriters.h"
#include "FileSystems.h"
#include "GameModernWarfare5.h"
#include "GameModernWarfare5Structures.h"
#include "VfxLayout.h"
#include "MapLive.h"
#include "ScriptExport.h"
#include "SettingsManager.h"
#include "Strings.h"

#include "Games/IW/IWZone.h"
#include "Games/IW/IwBesideZones.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwEntityKeys.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "Games/Treyarch/TreyarchPackages.h"
#include "WraithNameIndex.h"
#include "XSUBCache.h"

#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <mutex>
#include <set>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace
{
    namespace fs = std::filesystem;

    using DiskGame::Context;
    using DiskGame::Kind;
    using DiskGame::Totals;

    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;   // the names' hashes, as the index keeps them

    // XModel (0x180, MW5XModel): name 8, LOD count u8 0x12, bone ids 0xb8, LODs (0x48: xmodelsurfs
    // at 0, the surfaces the game copies from it at 8) behind 0x100; XModelSurfs keeps its surfaces at 8
    constexpr int64_t ModelName = 8, ModelLodCount = 0x12, LodSize = 0x48;
    constexpr int64_t LodModelSurfs = 0, LodSurfs = 8, ModelSurfsSurfs = 8;
    // GfxImage (0x48, MW5GfxImage): hash 0, mip count u8 0x2e (24-byte records at 0x30), a primed
    // level 0x38, pixels 0x40 (u32 0x18 bytes)
    constexpr int64_t ImageMipCount = 0x2e, ImagePrimed = 0x38, ImagePixels = 0x40, ImagePixelsSize = 0x18;
    // Material (0x60, MW5XMaterial): image count u8 0x18, techset 0x28, 16-byte {u32 semantic, image *} 0x30
    // The campaign's build (sp22-cod.exe, the iw9_sp tables) has an older XModel (0x170: bone ids 0xb0,
    // LODs behind 0xf8) and material (0x78: its name at 8, image count u8 0x20, techset 0x30, images 0x38)
    struct HeaderLayout
    {
        int64_t ModelBones, ModelLods, MatImageCount, MatTechset, MatImages;
    };
    constexpr HeaderLayout Multiplayer{ 0xb8, 0x100, 0x18, 0x28, 0x30 }, Solo{ 0xb0, 0xf8, 0x20, 0x30, 0x38 };
    // xanim (0xd8, MW5XAnim): name 8, bones 0x10, notetracks 0x20 (count u8 0x7a), delta parts 0x28,
    // frame count u16 0x5e, stream list 0xd0 (u32 count 0xb4, 0x10-byte {key, u32 size})
    constexpr int64_t AnimName = 8, AnimBones = 0x10, AnimNotes = 0x20, AnimNoteCount = 0x7a, AnimDeltas = 0x28, AnimFrames = 0x5e, AnimStreams = 0xd0,
                      AnimStreamCount = 0xb4;
    // vfx (0x80): name 8, emitters 0x10 (count i32 0x1c)
    constexpr int64_t FxName = 8, FxEmitters = 0x10;

    // the Xbox app's copy keeps the campaign's zones in this folder; they are another build's
    // (sp22-cod.exe: an xmodel or a hwconfig of the multiplayer's tables runs past the zone's end),
    // read by the profile of that build's own tables
    constexpr const char* CampaignFolder = "sp22";
    constexpr const char* CampaignProfile = "iw9_sp";

    class IW9Zone final : public IWZone
    {
    public:
        // Campaign: a zone of sp22\ (its own build's tables, its game flags the campaign's)
        IW9Zone(const std::string& Path, bool Campaign) : IWZone(Path), Campaign(Campaign), L(Campaign ? Solo : Multiplayer)
        {
            // a model's LODs may be another zone's xmodelsurfs: those zones are loaded beside first;
            // its material headers read as the zones defining them have them
            if (const auto* Models = ExporterOf(Kind::Model))
                Exports(Kind::Model, [this, Read = *Models](const Context& C, Totals& T) {
                    LoadMeshesBeside();
                    WithMaterialsElsewhere([&] { Read(C, T); });
                });
            Exports(Kind::Map, [this](const Context& C, Totals& T) {
                LoadMeshesBeside();
                WithMaterialsElsewhere([&] { ExportMap(C, T); });
            });
            Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
            Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
            // scriptfile (0x28) {hash, compressed size 8, size 0xc, bytecode size 0x10, buffer 0x18, bytecode
            // 0x20}: an IW .gscbin (Modern Warfare 2019's, its name a hash), gsc-tool's iw9
            ExportsScriptFiles(Scripts::GscToolBin("iw9"));
            // rawfile (0x20) and luafile (0x18) {hash, i32 size 8, buffer 0x10}, as Modern Warfare III's
            ExportsHashedRawfiles(8, 0x10);
            ExportsMaterialLinks(MaterialLinkLayout{ L.MatImageCount, L.MatImageCount, -1, L.MatImages });
            // soundbank (0x180): aliases 0x28 (u32 count 0x20) of 0x30 {entries 0, hash 8, u16 count
            // 0x18}, an entry 0x40 with its sndasset at 0x30 (Modern Warfare III's, the bank 0x10 longer)
            ExportsSoundLinks({ 0x28, 0x20, 0x30, 0x8, 0x0, 0x18, 0x40, 0x30 });
            const auto Decrypt = [this](const std::string& Raw) { return Decrypted(Raw); };
            // stringtable (0x28): Modern Warfare III's
            ExportsColumnTables(ColumnTypes::Mwiii, Decrypt);
            ExportsAssetRefs(Decrypt);
            // the zone's entities, one TSV: map_ents' pairs at 8 (Modern Warfare III's table)
            Exports(Kind::MapEnts, [this](const Context& C, Totals& T) {
                std::vector<IwctxReaders::MapEntity> Ents;
                if (const int64_t Ents0 = Root("map_ents"); Ents0 >= 0)
                    IwctxReaders::EntityPairs(Image(), Ents0 + 8, [this](uint64_t A) { return Off(A); }, [this](int64_t P) { return PointerAt(P); },
                                              Ents, IwEntityKeys::Scheme::Fields);
                IwctxReaders::ExportMapEnts(C, T, Name(), Ents);
            });
            // scriptable and scriptablevariant, the weapon assets: struct dumps by offset (a weapon's
            // and an attachment's name at 8)
            ExportsStructDumps(Kind::Scriptables, { { "scriptable" }, { "scriptablevariant" } }, Decrypt);
            ExportsStructDumps(Kind::Weapons,
                               { { "weapon", 8 }, { "attachment", 8 }, { "weaponaccuracy" }, { "weapontrigger" }, { "animpkg" }, { "suit" } }, Decrypt);
            // scriptbundle (0x30): a tree of its own (ExportBundles)
            Exports(Kind::ScriptBundles, [this](const Context& C, Totals& T) { ExportBundles(C, T); });
            // material (0x60) as JSON with its atlas (what an effect's frames are), its images by the
            // image kind
            ExportsMaterials("material", Treyarch::MaterialKind(Materials(), [this](uint64_t A, nlohmann::ordered_json& J) {
                Vfx::AddAtlas(J, IW9::VfxLayout(this->Campaign), Image(), Off(A));
            }));
            // vfx (ParticleSystemDef, 0x80, its name at 8) as the vfx core's JSON (Games/IW/Vfx.h,
            // VfxLayout.cpp); the assets its modules link named as their kinds name them
            Exports(Kind::Fx, [this](const Context& C, Totals& T) {
                std::unordered_map<int64_t, Kind> Kinds;
                for (const auto& I : Walk().Instances)
                    if (OwnerIs(I, "xmodel")) Kinds[I.Pos] = Kind::Model;
                    else if (OwnerIs(I, "material")) Kinds[I.Pos] = Kind::Material;
                auto Z = EffectView();
                Z.AssetName = [this, &Kinds](int64_t Pos) {
                    const auto It = Kinds.find(Pos);
                    return AssetName(It != Kinds.end() ? It->second : Kind::Fx, Pos);
                };
                WithMaterialsElsewhere([&] {
                    Z.ReadMaterials(C, Materials());
                    Vfx::Counts N;
                    ExportEffects(C, T, "vfx", [&](int64_t Pos, const std::string& Name, std::string& J) {
                        return Vfx::ReadSystem(Z, IW9::VfxLayout(this->Campaign), Pos, Name, J, &N);
                    });
                    // their materials' images, the others needed from the zones holding them
                    if (C.Kinds.count(Kind::Image) && !N.Images.empty()) ExportTextures(N.Images, C, T);
                    for (const auto& [K, V] : N.Named()) Counter(K) += V;
                });
            });
        }

        // a name-only header, defined in another zone: a model with neither skeleton nor LODs, an
        // image with no levels and no pixels, a material with neither images nor techset, an anim
        // of its hash and name only
        bool IsReference(Kind K, const std::string& Name, int64_t Pos) const override
        {
            if (Name.empty()) return true;
            if (K == Kind::Model) return PointerAt(Pos + L.ModelBones) == 0 && PointerAt(Pos + L.ModelLods) == 0;
            if (K == Kind::Image) return At<uint8_t>(Image(), Pos + ImageMipCount) == 0 && PointerAt(Pos + ImagePixels) == 0 && PointerAt(Pos + ImagePrimed) == 0;
            if (K == Kind::Material) return At<uint8_t>(Image(), Pos + L.MatImageCount) == 0 && PointerAt(Pos + L.MatTechset) == 0;
            if (K == Kind::Fx) return PointerAt(Pos + FxEmitters) == 0;
            if (K == Kind::Anim)
                return PointerAt(Pos + AnimBones) == 0 && PointerAt(Pos + AnimNotes) == 0 && At<uint8_t>(Image(), Pos + AnimNoteCount) == 0 &&
                       PointerAt(Pos + AnimDeltas) == 0 && At<uint16_t>(Image(), Pos + AnimFrames) == 0 && PointerAt(Pos + AnimStreams) == 0;
            return false;
        }
        // an xanim whose keys are in no package found: without --install, or streamed on demand
        const char* Unwritable(Kind K, int64_t Pos) const override
        {
            if (K != Kind::Anim || PointerAt(Pos + AnimStreams) == 0) return nullptr;
            const int64_t List = Off(PointerAt(Pos + AnimStreams));
            const uint32_t Count = At<uint32_t>(Image(), Pos + AnimStreamCount);
            if (List < 0 || List + (int64_t)Count * 0x10 > (int64_t)Image().size()) return nullptr;
            auto* Held = ZonePackages();
            if (Held != nullptr) Held->WaitForPackageCacheLoad();
            for (uint32_t S = 0; S < Count; S++)
                if (const uint64_t Key = At<uint64_t>(Image(), List + (int64_t)S * 0x10); Key != 0 && (Held == nullptr || !Held->Exists(Key)))
                    return "anims_data_not_installed";
            return nullptr;
        }
        // (a transient zone is indexed for its parts only: a reference is not pulled from one, as an
        // export of a global zone would then open thousands of them)
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            if (ExportNaming::Lower(Name()).ends_with("_tr")) return;
            ZonekitZone::DefinesAt(Out);
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "image"))
                {
                    const std::string N = AssetName(Kind::Image, I.Pos);
                    if (!IsReference(Kind::Image, N, I.Pos)) Out.push_back({ { Kind::Image, N }, I.Pos });
                }
        }
        std::string IndexKey() const override { return ZonekitZone::IndexKey() + "_images1+parts2+materials1+anims1"; }
        // what other zones' LODs name and this one holds (the install index's parts): its
        // xmodelsurfs with surfaces, by name hash
        void Parts(std::vector<std::pair<std::string, uint64_t>>& Out) const override
        {
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "xmodelsurfs") && PointerAt(I.Pos + ModelSurfsSurfs) != 0)
                    Out.emplace_back("xmodelsurfs", At<uint64_t>(Image(), I.Pos) & HashMask);
        }
        // localize (0x10): the key's hash at 0 (named when fnv1a_localize.wni knows it), the text at 8
        // encrypted with the string cipher (strings.cipher.txt, DecryptString 0x3c60a30)
        void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const override
        {
            const uint64_t Hash = At<uint64_t>(Image(), Pos) & HashMask;
            const auto Found = CoDAssets::AssetNameCache.NameDatabase.find(Hash);
            Key = Found != CoDAssets::AssetNameCache.NameDatabase.end() ? Found->second : std::format("localize_{:x}", Hash);
            if (!CipherDecrypt(StringAt(PointerAt(Pos + 8)), Text)) Text.clear();
        }
        void Served(bool On) override
        {
            if (!On) return;
            CoDAssets::GameFlags = Campaign ? SupportedGameFlags::SP : SupportedGameFlags::MP;
            Beside.Serve();
        }

        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;

    protected:
        // the campaign's own build (sp22-cod.exe): its own tables, iw9_sp
        const char* Profile() const override { return Campaign ? CampaignProfile : "iw9"; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("IW9"); }
        VirtualGameSession::Handlers Handlers() override
        {
            static std::once_flag Setup;
            // fnv1a_localize.wni: localize key names (FNV-1a 64 of the lower-case key, the asset-name hash)
            std::call_once(Setup, [] {
                GameModernWarfare5::PerformInitialSetup();
                CoDAssets::AssetNameCache.LoadIndex((std::filesystem::path(FileSystems::GetApplicationPath()) / "package_index" / "fnv1a_localize.wni").string());
            });
            return { SlotString, DiskImage };
        }
        // resolve_deref 0x6a588c0: an asset's back reference names the slot holding its pointer
        bool DerefAssetPointers() const override { return true; }
        void Fixups() override
        {
            Served(true);
            // the zone's script strings, decrypted (the bones and notetracks name theirs by slot): one
            // the profile's cipher table cannot decrypt is left empty, named by its slot
            Slots = InlineScriptStrings(Zone());
            for (auto& S : Slots)
                if (std::string Text; CipherDecrypt(S, Text)) S = std::move(Text);
                else S.clear(), Counter("strings_not_decrypted")++;
            Counter("lods_without_surfaces") += LinkLods();
        }

        // a model or an anim by its name (at 8), an image, a material or a sound by the hash at 0
        std::string AssetName(Kind K, int64_t Pos) const override
        {
            if (K == Kind::Model || K == Kind::Anim || K == Kind::Fx)
            {
                const std::string N = StringAt(PointerAt(Pos + (K == Kind::Model ? ModelName : K == Kind::Fx ? FxName : AnimName)));
                if (!N.empty()) return Strings::Replace(N, "::", "_");
            }
            const char* Prefix = K == Kind::Model ? "xmodel" : K == Kind::Anim ? "xanim" : K == Kind::Image ? "ximage"
                               : K == Kind::Sound ? "xsound" : K == Kind::Script ? "script" : K == Kind::Rawfile ? "rawfile"
                               : K == Kind::Data ? "stringtable" : K == Kind::Material ? "xmaterial" : K == Kind::Fx ? "vfx" : "asset";
            return CoDAssets::GetHashedName(Prefix, At<uint64_t>(Image(), Pos) & HashMask);
        }

    private:
        bool Campaign;
        HeaderLayout L;
        IwBeside::Set Beside;
        bool BesideTried = false;
        bool BooksTried = false;

        // The material headers (IsReference) no material of this zone stands for: the zones the
        // install index says define them, the fewest first, booked by their name hashes
        void BookMaterialsElsewhere()
        {
            if (BooksTried) return;
            BooksTried = true;
            IWMaterialBooks::Layout B;
            B.Profile = Profile();
            B.Hashed = true, B.HashMask = HashMask;
            B.ImageCount = L.MatImageCount, B.Images = L.MatImages;
            B.Slots = -1, B.SlotSize = 0x10, B.SlotImage = 8;
            const auto Headers = MaterialHeaders();
            IWZone::BookMaterialsElsewhere(
                Headers.size(), [&](const DiskGame::ZoneIndex& Index, size_t K) { return Index.DefinedIn({ Kind::Material, Headers[K] }); },
                false, B);
        }

        // Work with the material headers read as the zones defining them have them, their images
        // named as the image kind names them
        void WithMaterialsElsewhere(const std::function<void()>& Work)
        {
            BookMaterialsElsewhere();
            const CoDAssets::Scoped Using(GameModernWarfare5::ImagesElsewhere, [this](const std::string& Hash, IWMaterialBooks::ImageList& Out) {
                return HashedImagesElsewhere(Hash, Out, [](uint64_t H) { return CoDAssets::GetHashedName("ximage", H); });
            });
            Work();
        }

        // the live material reader, the usage of the colour (semantic 0) by the reader
        decltype(Treyarch::EffectZone::Material) Materials()
        {
            return Treyarch::MaterialReader([](uint64_t A) { return GameModernWarfare5::ReadXMaterial(A); }, [this](uint64_t A) { return Off(A); });
        }

        // a material's texture: the live reader over the served zone, its levels from the packages
        static std::unique_ptr<XImageDDS> DiskImage(const XImage_t& Image)
        {
            return ServedZone<IW9Zone>() == nullptr ? nullptr : GameModernWarfare5::LoadXImage(Image);
        }

        // Each LOD's surface pointer as the game's load-time fixup writes it (lod.surfs =
        // modelSurfs->surfs), the LODs behind the model's pointer at 0x100
        size_t LinkLods()
        {
            size_t Unlinked = 0;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "xmodel")) continue;
                const int64_t Lods = Off(PointerAt(I.Pos + L.ModelLods));
                if (Lods < 0) continue;
                const int64_t N = At<uint8_t>(Image(), I.Pos + ModelLodCount);
                for (int64_t Lod = 0; Lod < N; Lod++)
                {
                    const int64_t Base = Lods + Lod * LodSize;
                    const uint64_t ModelSurfs = PointerAt(Base + LodModelSurfs);
                    if (!Live().Contains(ModelSurfs)) continue;
                    const uint64_t Surfs = PointerAt(Off(ModelSurfs) + ModelSurfsSurfs);
                    if (!Live().Contains(Surfs))
                    {
                        Unlinked++;
                        continue;
                    }
                    Live().Link((uint64_t)(Base + LodSurfs), (uint64_t)Off(Surfs));
                }
            }
            return Unlinked;
        }

        // The LODs whose xmodelsurfs is a name-only header here (its surfaces in another zone: a
        // transient `_tr` zone most of the time), by the offset of the LOD and the xmodelsurfs' hash
        std::vector<std::pair<int64_t, uint64_t>> LodsElsewhere() const
        {
            std::vector<std::pair<int64_t, uint64_t>> Out;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "xmodel")) continue;
                const int64_t Lods = Off(PointerAt(I.Pos + L.ModelLods));
                if (Lods < 0) continue;
                const int64_t N = At<uint8_t>(Image(), I.Pos + ModelLodCount);
                for (int64_t Lod = 0; Lod < N; Lod++)
                {
                    const int64_t Base = Lods + Lod * LodSize, Surfs = Off(PointerAt(Base + LodModelSurfs));
                    if (Surfs >= 0 && PointerAt(Surfs + ModelSurfsSurfs) == 0) Out.emplace_back(Base, At<uint64_t>(Image(), Surfs) & HashMask);
                }
            }
            return Out;
        }

        // Loads the zones holding the xmodelsurfs this zone's LODs name only (the index's parts,
        // Games/IW/IwBesideZones.h) and points each such LOD at their surfaces. Once, before the models.
        void LoadMeshesBeside()
        {
            if (BesideTried || Owner == nullptr || Install.empty()) return;
            BesideTried = true;
            const auto Lods = LodsElsewhere();
            Counter("model_lods_elsewhere") += Lods.size();
            if (Lods.empty()) return;
            std::set<uint64_t> Wanted;
            for (const auto& L : Lods) Wanted.insert(L.second);
            const std::vector<uint64_t> Hashes(Wanted.begin(), Wanted.end());
            std::vector<std::string> Paths;
            size_t NotIndexed = 0;
            if (!ZonesHolding(Hashes.size(), [&](const DiskGame::ZoneIndex& Index, size_t K) { return Index.PartIn("xmodelsurfs", Hashes[K]); }, false,
                              Paths, NotIndexed))
            {
                Counter("model_lods_no_index")++;
                return;
            }
            Counter("model_meshes_not_indexed") += NotIndexed;
            std::string ProfileError;
            const auto* Loaded = ExportWriters::ZoneProfile(Profile(), ProfileError);
            if (Loaded == nullptr || Paths.empty()) return;
            std::map<std::string, size_t> Counts;
            Beside.Load(Paths, *Loaded, Live().Origin() + Image().size(), Counts);
            for (const auto& [K, N] : Counts) Counter(K) += N;
            // each xmodelsurfs with surfaces in the zones loaded beside: its served address and theirs
            std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> Meshes;
            for (const auto& Z : Beside.All())
                for (const auto& I : Z->R.Instances)
                    if (I.Owner < Z->R.OwnerNames.size() && Z->R.OwnerNames[I.Owner] == "xmodelsurfs" &&
                        (uint64_t)I.Pos + ModelSurfsSurfs + 8 <= Z->Bytes.size())
                        if (const uint64_t Surfs = ExportNaming::At<uint64_t>(Z->Bytes, I.Pos + ModelSurfsSurfs); Surfs != 0)
                            Meshes.try_emplace(ExportNaming::At<uint64_t>(Z->Bytes, I.Pos) & HashMask, Z->Base + (uint64_t)I.Pos, Surfs);
            for (const auto& [Base, H] : Lods)
            {
                const auto It = Meshes.find(H);
                if (It == Meshes.end()) continue;
                Live().Poke((uint64_t)(Base + LodModelSurfs), It->second.first);
                Live().Poke((uint64_t)(Base + LodSurfs), It->second.second);
                Counter("model_lods_beside")++;
            }
            Beside.Serve();
        }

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

        void ExportImages(const Context& C, Totals& T)
        {
            ImageList L;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "image") && !IsReference(Kind::Image, AssetName(Kind::Image, I.Pos), I.Pos)) L.Order.push_back(I.Pos);
            // the header past its hash (format, sizes, the levels' keys), the in-zone pixels, the extension
            L.KeyOf = [this](int64_t Pos, const std::string& Extension) {
                ExportWriters::ContentKey Key;
                const auto& Img = Image();
                for (int64_t K = 8; K < ImagePrimed && Pos + K < (int64_t)Img.size(); K++) Key.Mix(Img[(size_t)(Pos + K)]);
                const int64_t Pixels = Off(PointerAt(Pos + ImagePixels));
                const uint32_t Size = At<uint32_t>(Img, Pos + ImagePixelsSize);
                if (Pixels >= 0 && Pixels + (int64_t)Size <= (int64_t)Img.size())
                    for (uint32_t K = 0; K < Size; K++) Key.Mix(Img[(size_t)Pixels + K]);
                return Key.Mix(Extension).Key();
            };
            L.Decode = [this](int64_t Pos, const std::string& Name) {
                return GameModernWarfare5::LoadXImage(XImage_t(ImageUsageType::DiffuseMap, 0, Live().Addr((uint64_t)Pos), Name));
            };
            L.FailWhy = [this](int64_t Pos) { return std::string(Off(PointerAt(Pos + ImagePixels)) >= 0 ? "in zone" : "streamed"); };
            L.OnePerName = true;
            ExportImageList(C, T, L);
        }

        // Each sound asset (sndasset) through the live reader, its Opus data from the packages
        void ExportSounds(const Context& C, Totals& T)
        {
            auto& Kt = T.Kinds[Kind::Sound];
            ExportWriters::SoundSink Sink;
            const std::string Extension = ExportWriters::SoundExtension(Sink.Format());
            const std::string Dir = C.KindDir(Kind::Sound);
            std::vector<int64_t> Found;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "sndasset")) Found.push_back(I.Pos);
            std::set<std::string> Done;
            for (size_t N = 0; N < Found.size(); N++)
            {
                const int64_t Pos = Found[N];
                const std::string Full = AssetName(Kind::Sound, Pos);
                if (!C.Advance(N, Found.size(), Full)) break;
                if (!C.Wants(Kind::Sound, Full) || !Done.insert(Full).second) continue;
                const auto S = CoDAssets::GameInstance->Read<MW5SndAsset>(Live().Addr((uint64_t)Pos));
                if (S.StreamKey == 0 && S.StreamKeyEx == 0)
                {
                    Counter("sounds_without_data")++;
                    continue;
                }
                const uint64_t Key = S.StreamKey != 0 ? S.StreamKey : S.StreamKeyEx;
                if (!CoDAssets::GamePackageCache->Exists(Key))
                {
                    Counter("sounds_not_installed")++;
                    T.Lacks(Name(), Kind::Sound, Full, "streamed on demand (the game downloads it): in no package of the install");
                    continue;
                }
                Kt.Seen++;
                // not Opus: 4 a reverb impulse response (ImpulseResponse.h), 2 an ADM3 engine model
                // (Adm3.h), as Modern Warfare III's; another kept as it is, <name>.sound<format>.bin
                if (S.Format != MW5SoundOpus)
                {
                    const uint64_t Size = (uint64_t)(S.StreamKey != 0 ? S.Size : S.LoadedSize + 32) + S.SeekTableSize;
                    uint32_t Got = 0;
                    const auto Data = CoDAssets::GamePackageCache->ExtractPackageObject(Key, (int32_t)((Size + 4095ull) & ~15ull), Got);
                    const std::string Stem = ExportNaming::SafeFileName(fs::path(Full).stem().string());
                    const fs::path File = fs::path(Dir) / (Stem + ".sound" + std::to_string(S.Format) + ".bin");
                    const size_t Head = Data && Got >= 16 && *(const uint64_t*)((const uint8_t*)Data.get() + 8) == 0xFFFFFFFFFFFFFFFCull ? 32 : 0;
                    const auto* Bytes = (const uint8_t*)Data.get();
                    if (Data && Got > Head + 0x20 && ImpulseResponse::Is(Bytes + Head, Got - Head))
                    {
                        std::shared_ptr<const XSound> Ir = ImpulseResponse::Read(Bytes + Head, Got - Head);
                        if (Ir)
                        {
                            Counter("sounds_impulse_responses")++;
                            Sink.Write(ExportWriters::SourceOf(*Ir), fs::path(Dir) / (Stem + Extension), [this, &Kt, &T, Full](bool Ok, const std::string& Why, const std::string& Crash) {
                                if (Ok) Kt.Written++;
                                else T.Fail(Name(), Kind::Sound, Full, "impulse response not written: " + (Crash.empty() ? Why : Crash));
                            }, Ir);
                            continue;
                        }
                    }
                    std::map<std::string, size_t> Adm3Counts;
                    if (Data && Got > Head && Adm3::Find(Bytes + Head, Got - Head) == 0 && Adm3::Write(Bytes + Head, Got - Head, Dir, Stem, Adm3Counts))
                    {
                        Sink.Locked([&]() {
                            Kt.Written++;
                            for (const auto& [K, V] : Adm3Counts) Counter(K) += V;
                        });
                        continue;
                    }
                    if (Data && Got && ExportWriters::WriteBytes(File, (const uint8_t*)Data.get(), Got))
                    {
                        Kt.Written++;
                        Counter("sounds_raw_format_" + std::to_string(S.Format))++;
                    }
                    else
                        T.Fail(Name(), Kind::Sound, Full, "format " + std::to_string(S.Format) + ": its data not read");
                    continue;
                }
                CoDSound_t Sound;
                Sound.AssetName = ExportNaming::SafeFileName(fs::path(Full).stem().string());
                Sound.FullPath = ExportNaming::SafeSubPath(fs::path(Full).parent_path()).string();
                Sound.AssetPointer = Live().Addr((uint64_t)Pos);
                Sound.FrameRate = S.FrameRate;
                Sound.FrameCount = S.FrameCount;
                Sound.ChannelsCount = S.ChannelCount;
                Sound.IsFileEntry = false;
                Sink.Export(CoDAssets::Game, Sound, Dir, Extension, SoundExported(T, Full));
            }
            Sink.Finish();
        }
    };

    // ---- the level (C2M's ModernWarfare5.cs, its offsets checked against the iw9 tables)
    // GfxWorld (gfx_map, 0x5f58): name 8; its surfaces inline at 0x80 (count u32 0, brush models 0x58
    // (count u32 0x10, 56 bytes: first surface u32 48, end 52), 32-byte surfaces 0x68, material slots
    // 0x90, 128-byte vertex records 0xa0); its static models inline at 0x1d0 (as Modern Warfare III's)
    constexpr int64_t WorldName = 8, Surfs = 0x80, Dpvs = 0x1d0;
    constexpr int64_t SurfCount = 0, BrushCount = 0x10, Brushes = 0x58, SurfArray = 0x68, SurfMaterials = 0x90, SurfData = 0xa0;
    constexpr int64_t BrushSize = 56, BrushFirst = 48, BrushEnd = 52;
    // A surface (32): first index u32 4, vertex record u32 12, material u32 16, triangle count u16 20,
    // vertex count u16 24; its triangles plain u16 triples in its zone's index buffer
    constexpr int64_t SurfSize = 32, SfFaceIndex = 4, SfData = 12, SfMaterial = 16, SfTris = 20, SfVertices = 24;
    // A vertex record (128): offset x y z and scale (floats), its transient zone u32 16, uv layers u32
    // 28, byte offsets in that zone's buffer: positions (21-bit packed u64) 36, normals 40, colours
    // 48, uvs (two floats a layer) 52
    constexpr int64_t DataSize = 128, DtZone = 16, DtLayers = 28, DtXyz = 36, DtNormals = 40, DtColors = 48, DtUvs = 52;
    // gfx_map_trzone (0x168): its number u32 0x14; buffer size u32 0x18, index count 0x1c, the buffer
    // 0x28, u16 indices 0x30
    constexpr int64_t TrNumber = 0x14, TrBufferSize = 0x18, TrIndexCount = 0x1c, TrBuffer = 0x28, TrIndices = 0x30;
    // GfxWorldDpvsStatic: model count u32 4 (16-byte models at 0x58), collection count u32 8 (16
    // bytes at 0x68: first i32, count i32, model u16), placement count u32 0xc (24 bytes at 0xa8)
    constexpr int64_t DpModelCount = 4, DpModels = 0x58, DpColCount = 8, DpCols = 0x68, DpInstCount = 0xc, DpInsts = 0xa8;
    // the campaign's build (iw9_sp tables): its GfxWorldDpvsStatic 8 bytes longer before the models (0x60,
    // 0x70, 0xb0), col_map's shape list 8 bytes earlier (0xb8, size u32 0xb0)
    constexpr int64_t DpSpShift = 8, ClipSpShift = -8;

    bool IW9Zone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
    {
        const int64_t World = Root("gfx_map");
        if (World < 0) return false;
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();
        FILE* Dbg = Maps::DebugFile();
        Scene.Name = StringAt(PointerAt(World + WorldName));
        if (Scene.Name.empty()) Scene.Name = Name();

        // the transient zones here, by number
        struct TrZone
        {
            int64_t Buffer = -1, Indices = -1;
            uint32_t BufferSize = 0, IndexCount = 0;
        };
        std::unordered_map<uint32_t, TrZone> Zones;
        for (const auto& I : Walk().Instances)
        {
            if (!OwnerIs(I, "gfx_map_trzone")) continue;
            TrZone Z;
            Z.Buffer = Off(PointerAt(I.Pos + TrBuffer)), Z.Indices = Off(PointerAt(I.Pos + TrIndices));
            Z.BufferSize = At<uint32_t>(Img, I.Pos + TrBufferSize), Z.IndexCount = At<uint32_t>(Img, I.Pos + TrIndexCount);
            Zones[At<uint32_t>(Img, I.Pos + TrNumber)] = Z;
        }
        const int64_t S = World + Surfs;
        const uint32_t SurfaceCount = At<uint32_t>(Img, S + SurfCount);
        const int64_t Surfaces = Off(PointerAt(S + SurfArray)), Data = Off(PointerAt(S + SurfData));
        const int64_t Materials = Off(PointerAt(S + SurfMaterials)), BrushArray = Off(PointerAt(S + Brushes));
        const uint32_t Brushcount = At<uint32_t>(Img, S + BrushCount);
        if (Dbg)
            std::fprintf(Dbg, "[map] %s surfaces %u at %llx data %llx materials %llx brushes %u trzones %zu\n", Scene.Name.c_str(), SurfaceCount,
                         (long long)Surfaces, (long long)Data, (long long)Materials, Brushcount, Zones.size());
        if (Surfaces < 0 || Data < 0) return true;

        std::unordered_map<uint64_t, std::string> MaterialNames;
        const auto MaterialOf = [&](uint32_t Index) -> std::string {
            if (Materials < 0) return std::string();
            const uint64_t Address = PointerAt(Materials + (int64_t)Index * 8);
            auto Found = MaterialNames.find(Address);
            if (Found == MaterialNames.end())
                Found = MaterialNames.emplace(Address, Off(Address) < 0 ? std::string() : Maps::AddMaterial(Scene, GameModernWarfare5::ReadXMaterial(Address)))
                            .first;
            return Found->second;
        };
        // a vertex key: its surface in the high bits, its index in the surface in the low 16
        std::vector<int64_t> SurfData(SurfaceCount, -1);
        const Maps::WorldBuilder::Fetch Fetch = [&](uint32_t Key, Maps::Vertex& V) {
            const uint32_t Sf = Key >> 16, K = Key & 0xffff;
            if (Sf >= SurfaceCount || SurfData[Sf] < 0) return false;
            const int64_t D = SurfData[Sf];
            const auto Z = Zones.find(At<uint32_t>(Img, D + DtZone));
            if (Z == Zones.end() || Z->second.Buffer < 0) return false;
            const int64_t B = Z->second.Buffer, End = Z->second.BufferSize;
            const int64_t P = (int64_t)At<uint32_t>(Img, D + DtXyz) + K * 8;
            if (P + 8 > End) return false;
            const uint64_t Packed = At<uint64_t>(Img, B + P);
            const float Scale = At<float>(Img, D + 12);
            for (int A = 0; A < 3; A++) V.Pos[A] = (float)((Packed >> (21 * A)) & 0x1fffff) * Scale + At<float>(Img, D + A * 4);
            const int64_t N = (int64_t)At<uint32_t>(Img, D + DtNormals) + K * 4;
            if (N + 4 <= End)
            {
                const Vector3 Normal = MeshDecode::UnpackPackedQuat(At<uint32_t>(Img, B + N));
                V.Normal[0] = Normal.X, V.Normal[1] = Normal.Y, V.Normal[2] = Normal.Z;
            }
            const uint32_t Layers = std::max<uint32_t>(At<uint32_t>(Img, D + DtLayers), 1);
            const int64_t Uv = (int64_t)At<uint32_t>(Img, D + DtUvs) + K * 8 * Layers;
            if (Uv + 8 <= End)
            {
                V.Uv[0] = At<float>(Img, B + Uv);
                V.Uv[1] = At<float>(Img, B + Uv + 4);
            }
            const uint32_t Colors = At<uint32_t>(Img, D + DtColors);
            if (Colors != 0 && (int64_t)Colors + K * 4 + 4 <= End) std::memcpy(V.Color, Img.data() + B + Colors + K * 4, 4);
            return true;
        };
        // a blended surface's other UV sets: DtLayers pairs a vertex in a row, the first its Uv
        const Maps::WorldBuilder::FetchUvs MoreUvs = [&](uint32_t Key, float* Out, uint32_t Max) -> uint32_t {
            const uint32_t Sf = Key >> 16, K = Key & 0xffff;
            if (Sf >= SurfaceCount || SurfData[Sf] < 0) return 0;
            const int64_t D = SurfData[Sf];
            const auto Z = Zones.find(At<uint32_t>(Img, D + DtZone));
            if (Z == Zones.end() || Z->second.Buffer < 0) return 0;
            const uint32_t Layers = std::max<uint32_t>(At<uint32_t>(Img, D + DtLayers), 1);
            const int64_t Uv = (int64_t)At<uint32_t>(Img, D + DtUvs) + K * 8 * Layers;
            const uint32_t N = std::min(Layers - 1, Max);
            for (uint32_t L = 0; L < N; L++)
                if (Uv + (L + 2) * 8 <= (int64_t)Z->second.BufferSize)
                    std::memcpy(Out + L * 2, Img.data() + Z->second.Buffer + Uv + (L + 1) * 8, 8);
            return N;
        };
        // brush model 0 is the level, the others its movers (no brushes: every surface the level)
        const bool NoBrushes = BrushArray < 0 || Brushcount == 0;
        const auto Range = [&](uint32_t B) {
            if (NoBrushes) return std::make_pair(0u, SurfaceCount);
            const int64_t P = BrushArray + (int64_t)B * BrushSize;
            return std::make_pair(At<uint32_t>(Img, P + BrushFirst), At<uint32_t>(Img, P + BrushEnd));
        };
        Maps::BuildWorld(Scene, NoBrushes ? 1 : Brushcount, SurfaceCount, Range, Fetch, [&](uint32_t Sf, Maps::WorldBuilder& Mesh) {
            const int64_t P = Surfaces + (int64_t)Sf * SurfSize;
            const int64_t D = Data + (int64_t)At<uint32_t>(Img, P + SfData) * DataSize;
            if (D + DataSize > Size) return;
            SurfData[Sf] = D;
            const auto Z = Zones.find(At<uint32_t>(Img, D + DtZone));
            const uint16_t Tris = At<uint16_t>(Img, P + SfTris), Vertices = At<uint16_t>(Img, P + SfVertices);
            const uint32_t First = At<uint32_t>(Img, P + SfFaceIndex);
            const uint64_t LastIndex = static_cast<uint64_t>(First) + Tris * 3ull;
            if (Z == Zones.end() || Z->second.Indices < 0 || LastIndex > static_cast<uint64_t>(Z->second.IndexCount) + 1)
            {
                Counter("map_surfaces_unread") += 1;
                return;
            }
            const std::string Material = MaterialOf(At<uint32_t>(Img, P + SfMaterial));
            const int64_t Indices = Z->second.Indices + (int64_t)First * 2;
            for (uint32_t T = 0; T < Tris; T++)
            {
                uint32_t X[3];
                for (int K = 0; K < 3; K++) X[K] = At<uint16_t>(Img, Indices + (T * 3 + K) * 2);
                // in the game's order, as Modern Warfare III's world (clockwise seen from the front)
                if (X[0] >= Vertices || X[1] >= Vertices || X[2] >= Vertices ||
                    !Mesh.Triangle(Material, Sf << 16 | X[0], Sf << 16 | X[1], Sf << 16 | X[2]))
                    Counter("map_triangles_unread") += 1;
            }
        }, MoreUvs);

        // the static models: collections of placements of one model each
        const int64_t Dp = World + Dpvs;
        const uint32_t ModelCount = At<uint32_t>(Img, Dp + DpModelCount), CollectionCount = At<uint32_t>(Img, Dp + DpColCount);
        const uint32_t InstanceCount = At<uint32_t>(Img, Dp + DpInstCount);
        const int64_t DpShift = Campaign ? DpSpShift : 0;
        const int64_t SModels = Off(PointerAt(Dp + DpModels + DpShift)), Collections = Off(PointerAt(Dp + DpCols + DpShift)),
                      Instances = Off(PointerAt(Dp + DpInsts + DpShift));
        for (uint32_t K = 0; SModels >= 0 && Collections >= 0 && Instances >= 0 && K < CollectionCount; K++)
        {
            const int64_t Col = Collections + (int64_t)K * 16;
            const int32_t FirstInstance = At<int32_t>(Img, Col), Count = At<int32_t>(Img, Col + 4);
            const uint16_t Model = At<uint16_t>(Img, Col + 8);
            if (Model >= ModelCount || FirstInstance < 0 || Count < 0) continue;
            const uint64_t Address = PointerAt(SModels + (int64_t)Model * 16);
            const std::string ModelName = ModelAt(Address);
            if (ModelName.empty()) continue;
            Models.emplace(ModelName, Address);
            for (int64_t J = FirstInstance; J < (int64_t)FirstInstance + Count && J < (int64_t)InstanceCount; J++)
            {
                Maps::Instance In = Maps::PackedPlacement(Img, Instances + J * 24, true);
                In.Name = "smodel_" + std::to_string(J);
                In.Model = ModelName;
                Scene.StaticInstances.push_back(In);
            }
        }
        if (Dbg)
            std::fprintf(Dbg, "[map] static models %u collections %u instances %u placed %zu\n", ModelCount, CollectionCount, InstanceCount,
                         Scene.StaticInstances.size());

        // ---- the collision: Havok shapes, as Modern Warfare III's: col_map's shape list (0xc0, size
        // u32 0xb8), each collisiontile's mesh and compound (0x50 / u32 0x48, 0x68 / u32 0x60)
        if (const int64_t Clip = Root("col_map"); Clip >= 0)
        {
            Havok::LevelSource Src;
            Src.Locate = [this](uint64_t A, uint64_t N) -> const uint8_t* {
                const int64_t P = Off(A);
                return P >= 0 && (uint64_t)P + N <= Image().size() ? Image().data() + P : nullptr;
            };
            Src.ClipMap = Live().Addr((uint64_t)Clip);
            Src.ShapeList = 0xc0 + (Campaign ? ClipSpShift : 0), Src.ShapeListSize = 0xb8 + (Campaign ? ClipSpShift : 0);
            Src.TileShapes = { { 0x50, 0x48 }, { 0x68, 0x60 } };
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "collisiontile")) Src.Tiles.push_back(Live().Addr((uint64_t)I.Pos));
            std::map<std::string, size_t> Read;
            Havok::ReadLevel(Scene.Collision, Src, 32.0f, Read);
            for (const auto& [K, N] : Read) Counter("map_" + K) += N;
        }

        // ComWorld's lights (com_map: count u32 0x6c, 0xc0-byte records at 0x70: type byte 0, colour
        // 24, direction 36, origin 60, radius 72, cosHalfFovOuter 100; C2M's MW5ComPrimaryLight); the
        // campaign's records 0xb8 (their lightdef at 0xb0 as the multiplayer's, 8 bytes fewer after)
        LightLayout Lights;
        Lights.Count = 0x6c, Lights.Array = 0x70, Lights.Size = Campaign ? 0xb8 : 0xc0, Lights.TypeAt = 0;
        Lights.Color = 24, Lights.Dir = 36, Lights.Origin = 60, Lights.Radius = 72, Lights.CosHalfFov = 100;
        AddPrimaryLights(Scene, Lights);

        // the entities (map_ents' pairs at 8), and those naming a model this zone holds whole
        // (script_model...) placed by their origin and angles
        std::vector<IwctxReaders::MapEntity> Ents;
        if (const int64_t E = Root("map_ents"); E >= 0)
            IwctxReaders::EntityPairs(Img, E + 8, [this](uint64_t A) { return Off(A); }, [this](int64_t P) { return PointerAt(P); }, Ents,
                                      IwEntityKeys::Scheme::Fields);
        Scene.MapEnts += IwctxReaders::EntityText(Ents);
        std::unordered_map<std::string, uint64_t> Held;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "xmodel"))
            {
                const std::string N = AssetName(Kind::Model, I.Pos);
                if (!IsReference(Kind::Model, N, I.Pos)) Held.emplace(N, Live().Addr((uint64_t)I.Pos));
            }
        size_t K = 0;
        for (const auto& E : Ents)
        {
            const Maps::Entity Pairs(E.begin(), E.end());
            const auto M = Pairs.find("model");
            if (M == Pairs.end() || M->second.empty() || M->second[0] == '*') continue;
            const auto Found = Held.find(Strings::Replace(M->second, "::", "_"));
            if (Found == Held.end())
            {
                Counter("map_entity_models_elsewhere")++;
                continue;
            }
            Maps::Instance In;
            In.Name = "entity_" + std::to_string(K++);
            In.Model = Found->first;
            float Angles[3] = { 0, 0, 0 };
            Maps::EntityFloats(Pairs, "origin", In.Origin, 3);
            if (Maps::EntityFloats(Pairs, "angles", Angles, 3)) Maps::AnglesToAxis(Angles, In.Axis);
            Maps::EntityFloats(Pairs, "modelscale", &In.Scale, 1);
            if (In.Scale != 1.0f) Counter("map_entity_models_scaled")++;
            Scene.DynamicInstances.push_back(In);
            Models.emplace(Found->first, Found->second);
        }
        if (Dbg) std::fprintf(Dbg, "[map] meshes %zu lights %zu materials %zu\n", Scene.Objects.size(), Scene.Lights.size(), MaterialNames.size());
        return true;
    }

    // A zone of the campaign: one in a folder named sp22 (the Xbox app's copy keeps the campaign there)
    bool InCampaignFolder(const fs::path& P) { return Strings::ToLower(P.filename().string()) == CampaignFolder; }

    // Whether the campaign's tables are beside the exe; else Error says why its zones are not read
    // (never the multiplayer's tables instead: they read its zones wrong)
    bool CampaignReadable(std::string& Error)
    {
        std::string Why;
        if (ExportWriters::ZoneProfile(CampaignProfile, Why) != nullptr) return true;
        Error = std::string("Modern Warfare II's campaign (sp22) is another build of the game than its multiplayer, read by its "
                            "own tables (zonekit profile ") +
                CampaignProfile + "), not found beside GrayWolf: " + Why;
        return false;
    }

    // "mwii" the multiplayer, co-op and DMZ zones at the install's root (Steam's beta copy, the Xbox
    // app's full game: the same zone build), "mwii_sp" the campaign's (sp22\*.ff, the Xbox app's
    // copy only: another build, its own profile iw9_sp). A zone under sp22\ reads as the campaign's.
    class ModernWarfare2Game final : public DiskGame::IDiskGame
    {
    public:
        explicit ModernWarfare2Game(bool Campaign) : Campaign(Campaign) {}
        const char* Id() const override { return Campaign ? "mwii_sp" : "mwii"; }
        const char* Title() const override
        {
            return Campaign ? "Call of Duty: Modern Warfare II (2022) (campaign)" : "Call of Duty: Modern Warfare II (2022)";
        }
        const char* Engine() const override { return "IW9"; }
        std::vector<std::string> Aliases() const override
        {
            return Campaign ? std::vector<std::string>{ "iw9_sp", "mw2022_sp" } : std::vector<std::string>{ "iw9", "mw2022" };
        }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<IW9Zone>(std::string(), Campaign); }
        bool ImagesFromCdn() const override { return true; }

        // the campaign's zones (sp22\, or every one when the install given is that folder), else the
        // others
        bool ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override
        {
            if (Campaign && !CampaignReadable(Error)) return false;
            if (!IDiskGame::ListZones(Install, Options, Names, Error)) return false;
            const bool Given = InCampaignFolder(fs::path(Install).lexically_normal());
            std::erase_if(Names, [&](const std::string& N) {
                const fs::path P(N);
                const bool Sp = Given || (P.has_parent_path() && InCampaignFolder(*P.begin()));
                return Sp != Campaign;
            });
            if (Names.empty())
                Error = Campaign ? std::string("no campaign zone (") + CampaignFolder + "\\*.ff) in " + Install + ": only the Xbox app's copy has it"
                                 : "no multiplayer zone in " + Install + " (its campaign: --game mwii_sp)";
            return !Names.empty();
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

        // the index opens the zones that define shared assets: not the localized or server ones,
        // nor the techsets_ ones (no material there); the transient (_tr) zones for their LOD meshes
        bool IndexedZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                          std::string& Error) const override
        {
            if (!ListZones(Install, Options, Names, Error)) return false;
            std::erase_if(Names, [](const std::string& N) {
                const std::string F = Strings::ToLower(fs::path(N).filename().string());
                return F.rfind("eng_", 0) == 0 || F.rfind("fra_", 0) == 0 || F.rfind("srv_", 0) == 0 || F.rfind("techsets_", 0) == 0;
            });
            return !Names.empty();
        }
        bool IndexInParallel() const override { return true; }

        // the string cipher's strings (DiskGame::EnsureStringCipher): every zone's script strings but
        // the transient ones', and the localize texts of a language's zones
        const DiskGame::CipherSource* CipherStrings() const override
        {
            // (the Xbox app's exes are not readable: no published table found by them, the table is
            // rebuilt from the zones)
            static const auto Source = [](const char* Profile, const char* Exe) {
                DiskGame::CipherSource S;
                S.Profile = Profile;
                S.Exe = Exe;
                S.Reads = [](const std::string& Zone) { return !Strings::ToLower(Zone).ends_with("_tr.ff"); };
                S.Strings = [](const std::string&, ByteView Z, bool Language, std::vector<std::string>& Script, std::vector<std::string>& Localized) {
                    Script = IWZone::InlineScriptStrings(Z);
                    if (Language) IWZone::InlineLocalizeTexts(Z, Localized);
                };
                return S;
            };
            static const DiskGame::CipherSource Multiplayer = Source("iw9", "cod22-cod.exe"), Solo = Source(CampaignProfile, "sp22/sp22-cod.exe");
            return Campaign ? &Solo : &Multiplayer;
        }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const override
        {
            // the packages the live readers stream meshes, image levels and sounds from (--install)
            auto Packages = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XSUBCache>(Options.Install);
            if (!Options.Install.empty() && Packages == nullptr)
            {
                Error = "could not open the packages of " + Options.Install;
                return nullptr;
            }
            // a campaign zone: one under sp22\ (a copy elsewhere reads as multiplayer), read only by
            // its build's own tables
            const bool Sp = InCampaignFolder(fs::path(Path).parent_path());
            if (Sp && !CampaignReadable(Error)) return nullptr;
            auto Zone = std::make_unique<IW9Zone>(Path, Sp);
            Zone->ServesPackages(std::move(Packages));
            Zone->SetInstall(this, Options, Options.Install);
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }

    private:
        bool Campaign;
    };

    const ModernWarfare2Game Game(false), CampaignGame(true);
    const DiskGame::Registration Registered(Game), RegisteredCampaign(CampaignGame);
}
