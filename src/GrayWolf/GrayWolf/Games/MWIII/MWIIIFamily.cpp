#include "stdafx.h"

#include "MWIIIFamily.h"

#include "CoDAssets.h"
#include "ExportWriters.h"
#include "FileSystems.h"
#include "Strings.h"
#include "WraithNameIndex.h"
#include "XSUBCache.h"

#include "Games/Common/Adm3.h"
#include "Games/Common/ImpulseResponse.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwEntityKeys.h"
#include "Games/IW/Vfx.h"
#include "Games/MWIII/MWIIICamo.h"
#include "Games/MWIII/MWIIIReaders.h"
#include "Games/Treyarch/TreyarchPackages.h"

#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace MWIIIFamily
{
    namespace fs = std::filesystem;

    using DiskGame::Context;
    using DiskGame::Kind;
    using DiskGame::Totals;

    // XModel: name 8, LOD count u8 0x12; a LOD 0x48: xmodelsurfs at 0, the surfaces the game copies from
    // it at 8; XModelSurfs keeps its surfaces at 8
    constexpr int64_t ModelName = 8, ModelLodCount = 0x12, LodSize = 0x48;
    constexpr int64_t LodModelSurfs = 0, LodSurfs = 8, ModelSurfsSurfs = 8;
    // GfxImage: hash 0, in-zone size u32 0x18, mip count u8 0x2e (24-byte records at 0x30), the pointers
    // to its data from 0x38
    constexpr int64_t ImagePixelsSize = 0x18, ImageMipCount = 0x2e, ImageHeaderEnd = 0x38;
    // xanim (Modern Warfare III's 0xd0; Spec::AnimFields on): bones 8, notetracks 0x18 (count u8 0x72), delta
    // parts 0x20, frame count u16 0x56, stream list 0xc8 (u32 count 0xac, 0x10-byte {key, u32 size})
    constexpr int64_t AnimBones = 8, AnimNotes = 0x18, AnimNoteCount = 0x72, AnimDeltas = 0x20, AnimFrames = 0x56, AnimStreams = 0xc8,
                      AnimStreamCount = 0xac;

    void LoadLocalizeNames()
    {
        CoDAssets::AssetNameCache.LoadIndex((fs::path(FileSystems::GetApplicationPath()) / "package_index" / "fnv1a_localize.wni").string());
    }

    FamilyZone::FamilyZone(const std::string& Path, const Spec& Build) : IWZone(Path), S(Build)
    {
        // a model's LODs may be another zone's xmodelsurfs: those zones are loaded beside first;
        // its material headers read as the zones defining them have them
        if (const auto* Models = ExporterOf(Kind::Model))
            Exports(Kind::Model, [this, Read = *Models](const Context& C, Totals& T) {
                LoadMeshesBeside();
                WithMaterialsElsewhere([&] { Read(C, T); });
            });
        // the level's materials and its placed models' as a model's are read
        Exports(Kind::Map, [this](const Context& C, Totals& T) {
            if (S.MapMeshesBeside) LoadMeshesBeside();
            WithMaterialsElsewhere([&] { ExportMap(C, T); });
        });
        Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
        Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
        // rawfile (0x20) and luafile (0x18) {hash, i32 size 8, buffer 0x10}
        ExportsHashedRawfiles(8, 0x10);
        ExportsMaterialLinks(MaterialLinkLayout{ S.MatImageCount, S.MatTableCount >= 0 ? S.MatTableCount : S.MatImageCount, S.MatSlots, S.MatImages });
        // soundbank: aliases 0x28 (u32 count 0x20) of 0x30 {entries 0, hash 8, u16 count 0x18}, an entry
        // 0x40 with its sndasset at 0x30
        ExportsSoundLinks({ 0x28, 0x20, 0x30, 0x8, 0x0, 0x18, 0x40, 0x30 });
        // string tables and references, their strings encrypted as the localized ones
        const auto Decrypt = [this](const std::string& Raw) { return Decrypted(Raw); };
        ExportsColumnTables(ColumnTypes::Mwiii, Decrypt);
        ExportsAssetRefs(Decrypt);
        // the zone's entities, one TSV (IwctxReaders::ExportMapEnts): map_ents' pairs at 8
        Exports(Kind::MapEnts, [this](const Context& C, Totals& T) {
            std::vector<IwctxReaders::MapEntity> Ents;
            if (const int64_t Ents0 = Root("map_ents"); Ents0 >= 0)
                IwctxReaders::EntityPairs(Image(), Ents0 + 8, [this](uint64_t A) { return Off(A); }, [this](int64_t P) { return PointerAt(P); },
                                          Ents, IwEntityKeys::Scheme::Fields);
            IwctxReaders::ExportMapEnts(C, T, Name(), Ents);
        });
        // movie (0x38, the same in both titles and campaigns): the film's size u64 0x10, its keys' pointer 0x18,
        // their count u32 0x20, a piece's size u32 0x24; an image at 0x30
        ExportsMovies({ "movie", { { -1, 0x18, 0x20, 0x24, 0x10 } } });
        // scriptable and scriptablevariant: no key/value table, dumped by offset
        ExportsStructDumps(Kind::Scriptables, { { "scriptable" }, { "scriptablevariant" } }, Decrypt);
        ExportsFx("vfx", [this](const Context& C, Totals& T) {
            if (S.FxMaterialsElsewhere) WithMaterialsElsewhere([&] { ExportFx(C, T); });
            else ExportFx(C, T);
        });
    }

    // a name-only header, defined in another zone: a model with neither skeleton nor LODs, an image with
    // no levels and no pixels, a material with neither images nor techset, an anim of its hash (and name)
    // only: every other byte 0 in Modern Warfare III's global_shared_mp's 78 of 412 and ingame_base_mp's
    // 167 of 2 135 (code_post_gfx's void has no bone and no frame either but a notetrack: an anim of its own)
    bool FamilyZone::IsReference(Kind K, const std::string& Name, int64_t Pos) const
    {
        if (Name.empty()) return true;
        if (K == Kind::Model) return PointerAt(Pos + S.ModelBones) == 0 && PointerAt(Pos + S.ModelLods) == 0;
        if (K == Kind::Image)
            return At<uint8_t>(Image(), Pos + ImageMipCount) == 0 && PointerAt(Pos + S.ImagePixels) == 0 &&
                   (S.ImagePrimed < 0 || PointerAt(Pos + S.ImagePrimed) == 0);
        if (K == Kind::Material) return At<uint8_t>(Image(), Pos + S.MatImageCount) == 0 && PointerAt(Pos + S.MatTechset) == 0;
        if (K == Kind::Fx) return S.FxEmitters >= 0 && PointerAt(Pos + S.FxEmitters) == 0;
        if (K == Kind::Anim)
        {
            const int64_t A = Pos + S.AnimFields;
            return PointerAt(A + AnimBones) == 0 && PointerAt(A + AnimNotes) == 0 && At<uint8_t>(Image(), A + AnimNoteCount) == 0 &&
                   PointerAt(A + AnimDeltas) == 0 && At<uint16_t>(Image(), A + AnimFrames) == 0 && PointerAt(A + AnimStreams) == 0;
        }
        return false;
    }

    // an xanim whose keys are in no package found: without --install, or streamed on demand; read, its
    // keys would be garbage
    const char* FamilyZone::Unwritable(Kind K, int64_t Pos) const
    {
        const int64_t A = Pos + S.AnimFields;
        if (K != Kind::Anim || PointerAt(A + AnimStreams) == 0) return nullptr;
        const int64_t List = Off(PointerAt(A + AnimStreams));
        const uint32_t Count = At<uint32_t>(Image(), A + AnimStreamCount);
        if (List < 0 || List + (int64_t)Count * 0x10 > (int64_t)Image().size()) return nullptr;
        auto* Held = ZonePackages();
        if (Held != nullptr) Held->WaitForPackageCacheLoad();
        // (a key 0 is an empty buffer: Modern Warfare III's campaign's head looks have one of four)
        for (uint32_t I = 0; I < Count; I++)
            if (const uint64_t Key = At<uint64_t>(Image(), List + (int64_t)I * 0x10); Key != 0 && (Held == nullptr || !Held->Exists(Key)))
                return "anims_data_not_installed";
        return nullptr;
    }

    // (a transient zone is indexed for its parts only: a reference is not pulled from one, as an
    // export of a global zone would then open thousands of them)
    void FamilyZone::DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
    {
        if (ExportNaming::Lower(Name()).ends_with("_tr")) return;
        ZonekitZone::DefinesAt(Out);
        std::set<std::string> MaterialNames;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "image") || (S.DefinesMaterials && OwnerIs(I, "material")))
            {
                const Kind K = OwnerIs(I, "image") ? Kind::Image : Kind::Material;
                const std::string N = AssetName(K, I.Pos);
                if (!IsReference(K, N, I.Pos) && (K == Kind::Image || MaterialNames.insert(N).second)) Out.push_back({ { K, N }, I.Pos });
            }
    }

    std::string FamilyZone::IndexKey() const
    {
        return ZonekitZone::IndexKey() + (S.MeshesBeside ? "_images1+parts2+materials1+anims1" : "_images1+materials1+anims1");
    }

    // what other zones' LODs name and this one holds (the install index's parts): its xmodelsurfs with
    // surfaces, by name hash
    // A weapon part's transient zone, mp_<av|aw|ww|wv>_<part>_tr: the view and world models of a weapon's
    // part, with its variants (att_vm_p01_ar_mike4_rec_v11_att_vm_p01_ar_mike4_rec_v0). Its name does not
    // give its models' (Modern Warfare III's mp_av_ zones: 1 965 of 3 863 alone; the world models' l13
    // suffixes): they are read. On every one of the install's zones: 16 776 models of 3 195 zones in
    // Modern Warfare II, 30 560 of 7 034 in III, every one named.
    bool WeaponPartZone(const std::string& Zone)
    {
        const std::string N = ExportNaming::Lower(fs::path(Zone).stem().string());
        return N.size() > 9 && N.ends_with("_tr") &&
               (N.starts_with("mp_av_") || N.starts_with("mp_aw_") || N.starts_with("mp_ww_") || N.starts_with("mp_wv_"));
    }

    void FamilyZone::Listed(std::vector<DiskGame::AssetId>& Out) const
    {
        if (!WeaponPartZone(Name())) return;
        std::vector<std::pair<DiskGame::AssetId, int64_t>> All;
        ZonekitZone::DefinesAt(All);
        for (auto& [Id, Pos] : All)
            if (Id.K == Kind::Model) Out.push_back(std::move(Id));
    }

    void FamilyZone::Parts(std::vector<std::pair<std::string, uint64_t>>& Out) const
    {
        if (!S.MeshesBeside) return;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "xmodelsurfs") && PointerAt(I.Pos + ModelSurfsSurfs) != 0)
                Out.emplace_back("xmodelsurfs", At<uint64_t>(Image(), I.Pos) & HashMask);
    }

    // localize (0x10): the key's hash at 0 (named when fnv1a_localize.wni knows it), the text at 8
    // encrypted with the string cipher (strings.cipher.txt, DecryptString: Modern Warfare II 0x3c60a30,
    // III 0x46a9c70); a text a table rebuilt from the zones may have wrong left empty (LocalizedText)
    void FamilyZone::LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const
    {
        const uint64_t Hash = At<uint64_t>(Image(), Pos) & HashMask;
        const auto Found = CoDAssets::AssetNameCache.NameDatabase.find(Hash);
        Key = Found != CoDAssets::AssetNameCache.NameDatabase.end() ? Found->second : std::format("localize_{:x}", Hash);
        LocalizedText(StringAt(PointerAt(Pos + 8)), Text);
    }

    // the live readers read the campaign build's layouts while one of its zones is served
    void FamilyZone::Served(bool On)
    {
        if (!On) return;
        CoDAssets::GameFlags = S.Campaign ? SupportedGameFlags::SP : SupportedGameFlags::MP;
        Beside.Serve();
    }

    const ICoDGame& FamilyZone::LiveGame() const { return LiveGames::Get(S.Engine); }

    VirtualGameSession::Handlers FamilyZone::Handlers()
    {
        S.Read.Setup();
        return { SlotString, DiskImage };
    }

    void FamilyZone::Fixups()
    {
        Served(true);
        // the zone's script strings, decrypted (the notetracks name theirs by slot, and the bones of
        // Modern Warfare II): one the profile's cipher table cannot decrypt is left empty, named by its slot
        Slots = InlineScriptStrings(Zone());
        for (auto& Slot : Slots)
            if (std::string Text; CipherDecrypt(Slot, Text)) Slot = std::move(Text);
            else Slot.clear(), Counter("strings_not_decrypted")++;
        Counter("lods_without_surfaces") += LinkLods();
    }

    // a model (an anim or an effect: AnimFxNames) by its name at 8, anything else by the hash at 0
    std::string FamilyZone::AssetName(Kind K, int64_t Pos) const
    {
        if (K == Kind::Model || (S.AnimFxNames && (K == Kind::Anim || K == Kind::Fx)))
        {
            const std::string N = StringAt(PointerAt(Pos + ModelName));
            if (!N.empty()) return Strings::Replace(N, "::", "_");
        }
        if (K == Kind::Video) return IwctxReaders::MovieName(At<uint64_t>(Image(), Pos));
        const char* Prefix = K == Kind::Model ? "xmodel" : K == Kind::Anim ? "xanim" : K == Kind::Image ? "ximage"
                           : K == Kind::Sound ? "xsound" : K == Kind::Script ? "script" : K == Kind::Rawfile ? "rawfile"
                           : K == Kind::Data ? "stringtable" : K == Kind::Material ? "xmaterial" : K == Kind::Fx ? "vfx" : "asset";
        return CoDAssets::GetHashedName(Prefix, At<uint64_t>(Image(), Pos) & HashMask);
    }

    decltype(Treyarch::EffectZone::Material) FamilyZone::Materials()
    {
        return Treyarch::MaterialReader([Read = S.Read.Material](uint64_t A) {
            XMaterial_t M = Read(A);
            M.Constants.clear();   // (rows of bytes for the material adapters: no floats to write)
            return M;
        }, [this](uint64_t A) { return Off(A); });
    }

    void FamilyZone::ExportsFamilyMaterials()
    {
        ExportsMaterials("material", Treyarch::MaterialKind(Materials(), [this](uint64_t A, nlohmann::ordered_json& J) {
            Vfx::AddAtlas(J, S.VfxLayout(), Image(), Off(A));
        }));
    }

    // The material headers (IsReference) no material of this zone stands for: the zones the install
    // index says define them, the fewest first, booked by their name hashes (IWZone::BookMaterialsElsewhere).
    // Once, before the models are read. Modern Warfare III's campaign's from its global zones
    // (cp_bd_body_c_jup_sp_hero_farah_desert_lod0_tr's from global_stream_mp_cp_jup)
    void FamilyZone::BookMaterialsElsewhere()
    {
        if (BooksTried) return;
        BooksTried = true;
        IWMaterialBooks::Layout L;
        L.Profile = Profile();
        L.Hashed = true, L.HashMask = HashMask;
        L.ImageCount = S.MatImageCount, L.Images = S.MatImages;
        if (S.MatSlots >= 0) L.Slots = S.MatSlots, L.TableCount = S.MatTableCount;
        else L.Slots = -1, L.SlotSize = 0x10, L.SlotImage = 8;
        // the byte a hashed title's book keeps beside the images (elsewhere its sort key, not known in this
        // family): its surface flags' low byte, which holds the bit of a material never drawn
        L.SortKey = S.MatFlags;
        if (S.MatRowCount >= 0)
        {
            L.RowState = S.CamoWord.Takes, L.RowSemantic = S.CamoWord.Semantic, L.RowAt = (int64_t)S.CamoWord.Component * 4;
            L.RowSlots = S.MatRowSlots, L.RowCount = S.MatRowCount, L.Rows = S.MatRows;
        }
        // its atlas too, where the effects' headers are read as the zones defining them have them
        if (S.FxMaterialsElsewhere) L.AtlasRows = S.VfxLayout().MaterialAtlasRows, L.AtlasCols = S.VfxLayout().MaterialAtlasCols;
        const auto Headers = MaterialHeaders();
        IWZone::BookMaterialsElsewhere(
            Headers.size(), [&](const DiskGame::ZoneIndex& Index, size_t K) { return Index.DefinedIn({ Kind::Material, Headers[K] }); },
            false, L);
    }

    void FamilyZone::WithMaterialsElsewhere(const std::function<void()>& Work)
    {
        BookMaterialsElsewhere();
        const CoDAssets::Scoped Using(ImagesElsewhere(), [this](const std::string& Hash, IWMaterialBooks::ImageList& Out) {
            return HashedImagesElsewhere(Hash, Out, [](uint64_t H) { return CoDAssets::GetHashedName("ximage", H); });
        });
        const CoDAssets::Scoped Flags(FlagsElsewhere(), [this](const std::string& Hash, uint8_t& Surface, uint8_t& TakesCamo) {
            IWMaterialBooks::Extra E;
            if (S.MatFlags < 0 || MaterialsElsewhere == nullptr || !MaterialsElsewhere->Details(Hash, E) || E.SortKey < 0) return false;
            Surface = (uint8_t)E.SortKey, TakesCamo = E.State;
            return true;
        });
        const CoDAssets::Scoped Tally(UnpaintedTally(), &LeftUnpainted);
        Work();
        if (!LeftUnpainted.Headers.empty()) Counter("materials_elsewhere_paint_not_read") = LeftUnpainted.Headers.size();
    }

    // a material's texture: the live reader over the served zone, its levels from the packages
    std::unique_ptr<XImageDDS> FamilyZone::DiskImage(const XImage_t& Image)
    {
        const FamilyZone* Z = ServedZone<FamilyZone>();
        return Z == nullptr ? nullptr : Z->S.Read.Image(Image);
    }

    // every LOD record of every model of the zone, by its position
    void FamilyZone::EachLod(const std::function<void(int64_t Lod)>& Visit) const
    {
        for (const auto& I : Walk().Instances)
        {
            if (!OwnerIs(I, "xmodel")) continue;
            const int64_t Lods = Off(PointerAt(I.Pos + S.ModelLods));
            if (Lods < 0) continue;
            const int64_t N = At<uint8_t>(Image(), I.Pos + ModelLodCount);
            for (int64_t Lod = 0; Lod < N; Lod++) Visit(Lods + Lod * LodSize);
        }
    }

    // Each LOD's surface pointer as the game's load-time fixup writes it (lod.surfs = modelSurfs->surfs)
    size_t FamilyZone::LinkLods()
    {
        size_t Unlinked = 0;
        EachLod([&](int64_t Lod) {
            const uint64_t ModelSurfs = PointerAt(Lod + LodModelSurfs);
            if (!Live().Contains(ModelSurfs)) return;
            const uint64_t Surfs = PointerAt(Off(ModelSurfs) + ModelSurfsSurfs);
            if (!Live().Contains(Surfs)) Unlinked++;
            else Live().Link((uint64_t)(Lod + LodSurfs), (uint64_t)Off(Surfs));
        });
        return Unlinked;
    }

    // The LODs whose xmodelsurfs is a name-only header here (its surfaces in another zone: a
    // transient `_tr` zone most of the time), by the offset of the LOD and the xmodelsurfs' hash
    std::vector<std::pair<int64_t, uint64_t>> FamilyZone::LodsElsewhere() const
    {
        std::vector<std::pair<int64_t, uint64_t>> Out;
        EachLod([&](int64_t Lod) {
            const int64_t Surfs = Off(PointerAt(Lod + LodModelSurfs));
            if (Surfs >= 0 && PointerAt(Surfs + ModelSurfsSurfs) == 0) Out.emplace_back(Lod, At<uint64_t>(Image(), Surfs) & HashMask);
        });
        return Out;
    }

    // Loads beside the zones holding the xmodelsurfs this zone's LODs name only (found in the
    // install index's parts, Games/IW/IwBesideZones.h, the zone giving the most first) and points
    // each such LOD at the surfaces there, as the game's load-time fixup would (lod.surfs =
    // modelSurfs->surfs). Once per zone, before the models are read.
    void FamilyZone::LoadMeshesBeside()
    {
        if (BesideTried || !S.MeshesBeside || Owner == nullptr || Install.empty()) return;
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
        for (const auto& [Lod, H] : Lods)
        {
            const auto It = Meshes.find(H);
            if (It == Meshes.end()) continue;
            Live().Poke((uint64_t)(Lod + LodModelSurfs), It->second.first);
            Live().Poke((uint64_t)(Lod + LodSurfs), It->second.second);
            Counter("model_lods_beside")++;
        }
        Beside.Serve();
    }

    void FamilyZone::ExportImages(const Context& C, Totals& T)
    {
        ImageList L;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "image") && !IsReference(Kind::Image, AssetName(Kind::Image, I.Pos), I.Pos)) L.Order.push_back(I.Pos);
        // the header past its hash (format, sizes, the levels' keys), the in-zone pixels, the extension
        // a camo's flipbooks whole, when the models wear one (a plain export writes an array's first slice)
        const bool Sheets = !C.Camo.empty() && C.Camo != "none" && C.Camo != "list";
        L.KeyOf = [this, Sheets](int64_t Pos, const std::string& Extension) {
            ExportWriters::ContentKey Key;
            if (Sheets) Key.Mix(1);
            const auto& Img = Image();
            for (int64_t K = 8; K < ImageHeaderEnd && Pos + K < (int64_t)Img.size(); K++) Key.Mix(Img[(size_t)(Pos + K)]);
            const int64_t Pixels = Off(PointerAt(Pos + S.ImagePixels));
            const uint32_t Size = At<uint32_t>(Img, Pos + ImagePixelsSize);
            if (Pixels >= 0 && Pixels + (int64_t)Size <= (int64_t)Img.size())
                for (uint32_t K = 0; K < Size; K++) Key.Mix(Img[(size_t)Pixels + K]);
            return Key.Mix(Extension).Key();
        };
        L.Decode = [this, Sheets](int64_t Pos, const std::string& Name) {
            const CoDAssets::Scoped Whole(ArraysAsSheets(), bool(Sheets));
            return S.Read.Image(XImage_t(ImageUsageType::DiffuseMap, 0, Live().Addr((uint64_t)Pos), Name));
        };
        L.FailWhy = [this](int64_t Pos) { return std::string(Off(PointerAt(Pos + S.ImagePixels)) >= 0 ? "in zone" : "streamed"); };
        L.Absent = [this](int64_t Pos) { return std::string(LacksPackages() && Off(PointerAt(Pos + S.ImagePixels)) < 0 ? StreamedNoInstall : ""); };
        L.OnePerName = true;
        ExportImageList(C, T, L);
    }

    // the sounds ExportSounds writes, from their sndassets alone (one with no key has no data)
    bool FamilyZone::SoundHeaders(std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out, std::vector<int64_t>* Where) const
    {
        std::unordered_set<std::string> Done;
        for (const auto& I : Walk().Instances)
        {
            if (!OwnerIs(I, "sndasset")) continue;
            const auto Snd = At<SndAsset>(Image(), I.Pos);
            if (Snd.StreamKey == 0 && Snd.StreamKeyEx == 0) continue;
            const std::string Full = AssetName(Kind::Sound, I.Pos);
            if (!Done.insert(Full).second) continue;
            IwctxReaders::TellSound(Full, Snd.StreamKey != 0 ? Snd.Size : Snd.LoadedSize, Snd.FrameRate, Snd.ChannelCount, Snd.FrameCount, Out);
            if (Where) Where->push_back(I.Pos);
        }
        return true;
    }

    // Each sound asset (sndasset) through the live reader, its Opus data from the packages: read here in
    // the zone's order, decoded and written by the sink's pool
    void FamilyZone::ExportSounds(const Context& C, Totals& T)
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
            const auto Snd = CoDAssets::GameInstance->Read<SndAsset>(Live().Addr((uint64_t)Pos));
            if (Snd.StreamKey == 0 && Snd.StreamKeyEx == 0)
            {
                Counter("sounds_without_data")++;
                continue;
            }
            // the data the game streams on demand (English voice-over): listed by the *_cdn.xpak
            // packages, in no .xsub of the install until the game downloads it
            const uint64_t Key = Snd.StreamKey != 0 ? Snd.StreamKey : Snd.StreamKeyEx;
            if (!CoDAssets::InPackages(Key))
            {
                Counter("sounds_not_installed")++;
                T.Lacks(Name(), Kind::Sound, Full, LacksPackages() ? StreamedNoInstall : "streamed on demand (the game downloads it): in no package of the install");
                continue;
            }
            Kt.Seen++;
            if (Snd.Format != S.SoundOpus)
            {
                WriteOtherSound(Snd, Key, Full, Dir, Extension, Sink, T);
                continue;
            }
            CoDSound_t Sound;
            Sound.AssetName = ExportNaming::SafeFileName(fs::path(Full).stem().string());
            Sound.FullPath = ExportNaming::SafeSubPath(fs::path(Full).parent_path()).string();
            Sound.AssetPointer = Live().Addr((uint64_t)Pos);
            Sound.FrameRate = Snd.FrameRate;
            Sound.FrameCount = Snd.FrameCount;
            Sound.ChannelsCount = Snd.ChannelCount;
            Sound.IsFileEntry = false;
            Sink.Export(CoDAssets::Game, Sound, Dir, Extension, SoundExported(T, Full));
        }
        Sink.Finish();
    }

    // A sound that is not Opus: 4 a reverb impulse response (ImpulseResponse.h), 2 an ADM3 engine model
    // (Adm3.h); another, the game's object kept as it is, <name>.sound<format>.bin
    void FamilyZone::WriteOtherSound(const SndAsset& Snd, uint64_t Key, const std::string& Full, const std::string& Dir, const std::string& Extension,
                                     ExportWriters::SoundSink& Sink, Totals& T)
    {
        auto& Kt = T.Kinds[Kind::Sound];
        // sized as ReadXSound asks (the package object's own size is what comes back)
        const uint64_t Size = (uint64_t)(Snd.StreamKey != 0 ? Snd.Size : Snd.LoadedSize + 32) + Snd.SeekTableSize;
        uint32_t Got = 0;
        const auto Data = CoDAssets::ReadPackages(Key, Got, (int32_t)((Size + 4095ull) & ~15ull));
        const std::string Stem = ExportNaming::SafeFileName(fs::path(Full).stem().string());
        const auto* Bytes = (const uint8_t*)Data.get();
        // the 32-byte {0, -4, size} header the tagged objects start with
        const size_t Head = Data && Got >= 16 && *(const uint64_t*)(Bytes + 8) == 0xFFFFFFFFFFFFFFFCull ? 32 : 0;
        if (Data && Got > Head + 0x20 && ImpulseResponse::Is(Bytes + Head, Got - Head))
            if (std::shared_ptr<const XSound> Ir = ImpulseResponse::Read(Bytes + Head, Got - Head))
            {
                Counter("sounds_impulse_responses")++;
                Sink.Write(ExportWriters::SourceOf(*Ir), fs::path(Dir) / (Stem + Extension), [this, &Kt, &T, Full](bool Ok, const std::string& Why, const std::string& Crash) {
                    if (Ok) Kt.Written++;
                    else T.Fail(Name(), Kind::Sound, Full, "impulse response not written: " + (Crash.empty() ? Why : Crash));
                }, Ir);
                return;
            }
        std::map<std::string, size_t> Adm3Counts;
        if (Data && Got > Head && Adm3::Find(Bytes + Head, Got - Head) == 0 && Adm3::Write(Bytes + Head, Got - Head, Dir, Stem, Adm3Counts))
        {
            Sink.Locked([&]() {
                Kt.Written++;
                for (const auto& [K, V] : Adm3Counts) Counter(K) += V;
            });
            return;
        }
        if (Data && Got && ExportWriters::WriteBytes(fs::path(Dir) / (Stem + ".sound" + std::to_string(Snd.Format) + ".bin"), Bytes, Got))
        {
            Kt.Written++;
            Counter("sounds_raw_format_" + std::to_string(Snd.Format))++;
        }
        else
            T.Fail(Name(), Kind::Sound, Full, "format " + std::to_string(Snd.Format) + ": its data not read");
    }

    // vfx (ParticleSystemDef) as the vfx core's JSON (Games/IW/Vfx.h); the assets its modules link named
    // as their kinds name them (a model, a material, an effect)
    void FamilyZone::ExportFx(const Context& C, Totals& T)
    {
        std::unordered_map<int64_t, Kind> Kinds;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "xmodel")) Kinds[I.Pos] = Kind::Model;
            else if (OwnerIs(I, "material")) Kinds[I.Pos] = Kind::Material;
        auto Z = EffectView();
        Z.AssetName = [this, &Kinds](int64_t Pos) {
            const auto It = Kinds.find(Pos);
            return AssetName(It != Kinds.end() ? It->second : Kind::Fx, Pos);
        };
        Z.ReadMaterials(C, Materials());
        // the hash each material header of the zone goes by in the books, by the name written
        std::unordered_map<std::string, std::string> Headers;
        if (S.FxMaterialsElsewhere && MaterialsElsewhere != nullptr)
            for (const auto& [Pos, K] : Kinds)
                if (const std::string N = K == Kind::Material ? AssetName(K, Pos) : std::string(); !N.empty() && IsReference(K, N, Pos))
                    Headers.emplace(N, std::format("{:x}", At<uint64_t>(Image(), Pos) & HashMask));
        Vfx::Counts N;
        ExportEffects(C, T, "vfx", [&](int64_t Pos, const std::string& Name, std::string& J) {
            if (!Vfx::ReadSystem(Z, S.VfxLayout(), Pos, Name, J, &N)) return false;
            if (!Headers.empty())
                IWMaterialBooks::AddEffectDetails(J, *MaterialsElsewhere, [&](const std::string& Material) {
                    const auto It = Headers.find(Material);
                    return It == Headers.end() ? std::string() : It->second;
                });
            return true;
        });
        // their materials' images, the others needed from the zones holding them
        if (C.WithImages() && !N.Images.empty()) ExportTextures(N.Images, C, T);
        for (const auto& [K, V] : N.Named()) Counter(K) += V;
    }

    // ---- the game
    Game::Game(const Spec& Multiplayer, const Spec& Campaign, bool IsCampaign)
        : S(IsCampaign ? Campaign : Multiplayer), Solo(Campaign), Multi(Multiplayer)
    {
        Cipher.Profile = S.Profile;
        Cipher.Exe = S.Exe;
        Cipher.Reads = [](const std::string& Zone) { return !Strings::ToLower(Zone).ends_with("_tr.ff"); };
        Cipher.Strings = [](const std::string&, ByteView Z, bool Language, std::vector<std::string>& Script, std::vector<std::string>& Localized) {
            Script = IWZone::InlineScriptStrings(Z);
            if (Language) IWZone::InlineLocalizeTexts(Z, Localized);
        };
    }

    bool Game::IndexedZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                            std::string& Error) const
    {
        if (!ListZones(Install, Options, Names, Error)) return false;
        std::erase_if(Names, [this](const std::string& N) {
            const std::string F = Strings::ToLower(fs::path(N).filename().string());
            return (!S.MeshesBeside && F.ends_with("_tr.ff")) || F.rfind("eng_", 0) == 0 || F.rfind("fra_", 0) == 0 || F.rfind("srv_", 0) == 0 ||
                   F.rfind("techsets_", 0) == 0;
        });
        return !Names.empty();
    }

    const Spec& Game::BuildOf(const std::string& Path) const
    {
        return Strings::ToLower(fs::path(Path).parent_path().filename().string()) == Solo.Folder ? Solo : Multi;
    }

    const DiskGame::IDiskGame& Game::GameOfZone(const std::string& Path) const
    {
        const auto* Its = DiskGame::Find(BuildOf(Path).Id);
        return Its != nullptr ? *Its : *this;
    }

    std::unique_ptr<DiskGame::IDiskZone> Game::Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const
    {
        // the packages the live readers stream meshes, image levels and sounds from (--install)
        auto Packages = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XSUBCache>(Options.Install);
        if (!Options.Install.empty() && Packages == nullptr)
        {
            Error = "could not open the packages of " + Options.Install;
            return nullptr;
        }
        const Spec& Build = BuildOf(Path);
        if (&Build == &Solo && !CampaignReadable(Error)) return nullptr;
        auto Zone = MakeZone(Path, Build);
        Zone->ServesPackages(std::move(Packages));
        Zone->SetInstall(&GameOfZone(Path), Options, Options.Install);   // (its build's index)
        if (!Zone->Open(Error)) return nullptr;
        return Zone;
    }
}
