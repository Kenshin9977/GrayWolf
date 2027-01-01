#include "stdafx.h"

#include "ExportWriters.h"

// Black Ops III (T7) on the disk template: a ZonekitZone with the t7 profile, served to the live
// BO3 readers (GameBlackOps3). What is BO3's own: bone
// names from the zone's script strings (Bo3ZoneSlotStrings), pixels and streamed meshes from the
// .xpak packages beside the zone (XPAKCache, Bo3DescribeZoneImage), and sounds from the zone's
// snd/<locale> banks (Bo3ExportZoneSounds, zm_genesis' Salsa20 bank included).

#include "Bo3AnimOwners.h"
#include "Bo3MapEntities.h"
#include "Bo3MapLook.h"
#include "Bo3SlotStrings.h"
#include "Bo3SoundAliases.h"
#include "Bo3SoundNames.h"
#include "Bo3ZoneDataTables.h"
#include "Bo3ZoneImages.h"
#include "Bo3ZoneMaterials.h"
#include "Bo3ZoneRawfiles.h"
#include "Bo3ZoneSounds.h"
#include "CoDAssets.h"
#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "Gdt.h"
#include "Games/Common/WeaponFiles.h"
#include "Games/Treyarch/TreyarchAir.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "GameBlackOps3.h"
#include "LuaExport.h"
#include "Games/Treyarch/TreyarchMaps.h"
#include "Games/Treyarch/TreyarchProbeLight.h"
#include "MapLive.h"
#include "MapSky.h"
#include "MaterialDescription.h"
#include "XPAKCache.h"
#include "XboxPackages.h"
#include "ZonekitZone.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace
{
    // GfxImage: the name pointer at 0xf8 (formats: Bo3ZoneImages.cpp)
    constexpr int64_t ImageNameAt = 0xf8;

    // A string table's string hash (StringTable cells, StructuredTable cells and headers): djb2 of
    // the lower-case string, h = h * 33 + c from 5381
    uint32_t TableHash(const std::string& S)
    {
        uint32_t H = 5381;
        for (const char Ch : S) H = H * 33 + (uint8_t)std::tolower((unsigned char)Ch);
        return H;
    }

    // Why Bo3WriteZoneImages left images out, in its report's words (no_payload, no_dds, no_write)
    std::string NotWrittenWhy(const std::string& Report)
    {
        std::string Why;
        for (const char* Key : { "no_payload=", "no_dds=", "no_write=" })
        {
            const size_t At = Report.find(Key);
            if (At != std::string::npos) Why += " " + Report.substr(At, Report.find('\n', At) - At);
        }
        return Why;
    }

    // The install's own zone folder, for a zone outside it (a usermap's or a mod's,
    // usermaps/<name>/zone): its linker writes only what the game's packages do not hold, so most
    // of the stock models' meshes stay in those. Empty for the game's own zones. The install is the one
    // named, else the folder above that has a zone folder with base.xpak.
    std::string GameZoneFolder(const fs::path& Folder, const std::string& Install)
    {
        std::error_code Ec;
        std::vector<fs::path> Roots;
        if (!Install.empty()) Roots.push_back(Install);
        for (fs::path P = Folder; P.has_relative_path(); P = P.parent_path()) Roots.push_back(P.parent_path());
        for (const fs::path& Root : Roots)
            if (fs::is_regular_file(Root / "zone" / "base.xpak", Ec))
                return fs::equivalent(Root / "zone", Folder, Ec) ? std::string() : (Root / "zone").string();
        return std::string();
    }

    // The packages beside a zone, loaded once per folder for the run: a BO3 zone folder holds
    // dozens of .xpak files and indexing them is the slow part. A Game Pass copy splits the zone
    // folder across its packages (the MP maps' DLC holds no base.xpak): the same folder in the
    // game's other packages too.
    // Shared: a zone of another folder opened meanwhile (the install index built, a material book
    // read while a model is exported) or on another thread replaces the older folder's packages, and
    // whoever still reads them keeps them alive until done. The last two folders are kept: a map of the
    // game with models of a usermap goes from one to the other and back, a minute each time.
    std::shared_ptr<XPAKCache> PackagesFor(const std::string& FastFilePath, const std::string& Install = std::string())
    {
        static std::mutex Lock;
        static std::vector<std::pair<std::string, std::shared_ptr<XPAKCache>>> Kept;   // the last used first
        std::lock_guard<std::mutex> Guard(Lock);
        const std::string Want = fs::path(FastFilePath).parent_path().string();
        // (one folder however its path is written: as the user gave it, as the install index does)
        const std::string Key = ExportNaming::Lower(fs::path(Want).lexically_normal().string());
        auto It = std::find_if(Kept.begin(), Kept.end(), [&](const auto& K) { return K.first == Key; });
        if (It == Kept.end())
        {
            if (Kept.size() > 1) Kept.pop_back();
            auto Cache = std::make_shared<XPAKCache>();
            Cache->LoadPackagesIn(Want);
            for (const auto& Other : XboxPackages::SameFolderInGame(Want)) Cache->LoadPackagesIn(Other);
            if (const std::string Game = GameZoneFolder(Want, Install); !Game.empty()) Cache->LoadPackagesIn(Game);
            It = Kept.emplace(Kept.end(), Key, std::move(Cache));
        }
        std::rotate(Kept.begin(), It, std::next(It));
        return Kept.front().second;
    }

    class T7Zone final : public ZonekitZone
    {
    public:
        T7Zone(const std::string& Path, std::string Audio, std::string Acts)
            : ZonekitZone(Path), AudioFormat(std::move(Audio)), ActsExe(std::move(Acts))
        {
            using namespace DiskGame;
            // the live model and anim readers, with the packages beside the zone
            for (Kind K : { Kind::Model, Kind::Anim })
                Exports(K, [this, Base = *ExporterOf(K)](const Context& C, Totals& T) { WithPackages([&] { Base(C, T); }); });
            Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
            Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
            Exports(Kind::Rawfile, [this](const Context& C, Totals& T) { ExportRawfiles(C, T); });
            Exports(Kind::Data, [this](const Context& C, Totals& T) { ExportData(C, T); });
            // ScriptParseTree (54) {name, u32 len 8, buffer 0x10}: a GSCOBJ of the T7 VM, decompiled by acts
            Exports(Kind::Script, [this](const Context& C, Totals& T) {
                ExportScripts(C, T, Scripts::Acts, { { "scriptparsetree", [this](int64_t Pos, Scripts::Script& S) {
                                  S.Compiled = true;
                                  const int64_t Payload = Landed(Pos + 0x10);
                                  const uint32_t Size = At<uint32_t>(Zone(), Pos + 8);
                                  if (Payload < 0 || (uint64_t)Payload + Size > Zone().size()) return false;
                                  S.Bytes.assign(Zone().data() + Payload, Zone().data() + Payload + Size);
                                  return true;
                              } } });
            });
            // the placed models read through the live reader, which streams meshes from the packages
            Exports(Kind::Map, [this](const Context& C, Totals& T) { WithPackages([&] { ExportMap(C, T); }); });
            // Material: its techset, images and blend factors as JSON, its images by the image kind;
            // FxEffectDef (0x90, elements 0x260) as JSON
            ExportsEffects(GameBlackOps3::ReadXMaterial, Treyarch::EffectLayout::Bo3);
            // BO3's own assets as Mod Tools GDT entries (zonekit/profiles/t7/gdt, HydraX's tables)
            ExportsGdt();
            // the weapons' GDT entries read as the older games' weapon files (Games/Common/WeaponFiles)
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) { ExportWeaponStats(C, T); });
        }

        // its SndBanks' file specs (what Bo3SoundNames keeps of a zone)
        void SoundFileSpecs(Bo3SoundNames::Table& Out) const
        {
            for (const auto& I : Walk().Instances)
                if (I.Parent < 0 && OwnerIs(I, "sound")) Bo3ReadSoundFileSpecs(AliasView(), I.Pos, Out);
        }
        bool IndexAgain() const override { return WaitedOnNames; }
        const std::string& ZoneFile() const { return FastFilePath(); }

    protected:
        const char* Profile() const override { return "t7"; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        std::vector<const char*> SoundTypes() const override { return { "sound" }; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("T7"); }
        // pixels the BO3 way: inline after the image, or the largest mip from the packages
        VirtualGameSession::Handlers Handlers() override { return { SlotString, GameBlackOps3::LoadXImage }; }
        // the Ptr readers resolve an asset back reference with resolve_deref (0x1426640)
        bool DerefAssetPointers() const override { return true; }
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }
        void Fixups() override { Slots = Bo3ZoneSlotStrings(Zone()); }
        // A model with no local mesh (LOD0's own XSurfacePtr never resolves in this zone - a
        // shared collision/prop proxy defined once elsewhere) is a reference, not empty content.
        bool IsReference(DiskGame::Kind K, const std::string& Nm, int64_t Pos) const override
        {
            if (K == DiskGame::Kind::Model && !HasLocalMesh(Pos)) return true;
            // a script whose bytecode is not in this zone
            if (K == DiskGame::Kind::Script && (!Marked(Pos + 0x10) || At<uint32_t>(Zone(), Pos + 8) == 0)) return true;
            return ZonekitZone::IsReference(K, Nm, Pos);
        }
        // Localize (22): name at +8, read only when inline (else the entry is a reference); text at
        // +0, inline or a back reference to the same text earlier in the zone (the linker shares a
        // string between entries)
        void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Value) const override
        {
            Key = Text(Pos + 8);
            Value = Key.empty() ? std::string() : Shared(Pos);
        }

        // its characters' bodies and heads (Bo3AnimOwners::BodyHeads)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override { return Bo3AnimOwners::BodyHeads(*this); }

        // its string tables, and the facts its anims' owners are read from (Bo3AnimOwners.h)
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            Out.push_back(Bo3AnimOwners::ZoneFacts(*this));
        }

        // a sound alias by its hash: the zone's sound banks (Sound 10: AliasCount 0x20, the
        // aliases 0x28, 40 bytes each, name 0, hash 8), read once
        std::string AliasName(uint32_t Hash) const override
        {
            if (!AliasesRead)
            {
                AliasesRead = true;
                for (const auto& I : Walk().Instances)
                {
                    if (I.Parent >= 0 || !OwnerIs(I, "sound")) continue;
                    const uint32_t Count = At<uint32_t>(Image(), I.Pos + 0x20);
                    const int64_t List = Off(At<uint64_t>(Image(), I.Pos + 0x28));
                    for (uint32_t K = 0; List >= 0 && K < Count && K < 65536; K++)
                    {
                        const int64_t A = List + 40 * (int64_t)K;
                        const std::string N = StringAt(At<uint64_t>(Image(), A));
                        if (!N.empty()) Aliases.emplace(At<uint32_t>(Image(), A + 8), N);
                    }
                }
            }
            const auto It = Aliases.find(Hash);
            return It == Aliases.end() ? std::string() : It->second;
        }

    private:
        mutable bool AliasesRead = false;
        mutable std::unordered_map<uint32_t, std::string> Aliases;
        // the live readers stream mesh and pixel data through CoDAssets::GamePackageCache
        template <class F>
        void WithPackages(F&& Body)
        {
            Packages();
            const CoDAssets::Scoped Using(CoDAssets::GamePackageCache, HeldPackages);
            Body();
        }
        // the packages beside the zone, held by it once asked (its folder's; weighed per image)
        mutable std::shared_ptr<XPAKCache> HeldPackages;
        XPAKCache& Packages() const
        {
            if (!HeldPackages) HeldPackages = PackagesFor(FastFilePath(), Options.Install);
            return *HeldPackages;
        }
        void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T);
        bool DescribeImage(int64_t Pos, Bo3ZoneImage& Image) const;
        // the images with pixels (a package or inline), once per name, that Wants
        void Described(std::vector<Bo3ZoneImage>& Images, size_t& WithoutPixels,
                       const std::function<bool(const std::string&)>& Wants) const;
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override;
        // a campaign map names most of its materials by header: their adapter needs what draws them
        bool BooksShading() const override { return true; }
        // an image: the mip its export writes (the size the zone declares for it)
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override;
        void ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T);
        std::shared_ptr<const Bo3SoundNames::Table> SoundNames(const DiskGame::Context& C, bool Languages);
        bool WaitedOnNames = false;   // a sound name table an install index is gathering (IndexAgain)
        void ExportRawfiles(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportData(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportWeaponStats(const DiskGame::Context& C, DiskGame::Totals& T);
        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;
        void CompleteMapMaterials(Maps::MapScene& Scene) override;
        bool ColorTableAt(int64_t Field, std::string& Material, std::string& Image, uint32_t& Width, uint32_t& Height, std::vector<uint32_t>& Texels);
        void CheckBrushModels(const Maps::MapScene& Scene, const Maps::WorldLayout& L, uint32_t ClipModels);

        // The raw pointer field at Pos, unrelocated: the exact "== FollowsInline" test that gates a
        // deferred field, as opposed to Landed()'s "does it resolve at all".
        uint64_t Raw(int64_t Pos) const { return At<uint64_t>(Zone(), Pos); }
        bool Marked(int64_t Pos) const { return Raw(Pos) == Rules().Marker; }
        bool MarkedOrResident(int64_t Pos) const
        {
            const uint64_t V = Raw(Pos);
            return V == Rules().Marker || V == Rules().Resident;
        }
        // Where a resolved field's data landed (the relocation Relocate() applied); -1 when nothing
        // resolved it (a cross-zone reference).
        int64_t Landed(int64_t Pos) const
        {
            const uint64_t Addr = At<uint64_t>(Image(), Pos);
            return Addr >= VirtualGameSession::Base && Addr < VirtualGameSession::Base + Image().size()
                ? (int64_t)(Addr - VirtualGameSession::Base) : -1;
        }
        // ExportData's sub-kinds, one per real BO3 data-table shape (Bo3ZoneDataTables.cpp).
        void ExportMaterials(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportStringTables(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportStructuredTables(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportDdl(const DiskGame::Context& C, DiskGame::Totals& T);
        // A Ddl chain node's struct list (stride 0x38: name, then its own member NAMES, count@0xc/
        // list@0x10 stride 0x48) and enum list (stride 0x28: name, member NAME pointers directly,
        // count@0x8/list@0x10 stride 8 - each slot is itself a string pointer, not a struct).
        void ReadDdlStructs(int64_t Arr, uint32_t Count, std::vector<Bo3DdlStructDefCapture>& Out) const;
        void ReadDdlEnums(int64_t Arr, uint32_t Count, std::vector<Bo3DdlEnumDefCapture>& Out) const;

        std::string ZoneStr(int64_t Pos) const
        {
            std::string S;
            const auto& Z = Zone();
            for (int64_t P = Pos; P >= 0 && P < (int64_t)Z.size() && Z[(size_t)P]; P++) S.push_back((char)Z[(size_t)P]);
            return S;
        }
        // A deferred string field, read only when Marked() - the exact-inline gate above.
        std::string Text(int64_t Pos) const
        {
            if (!Marked(Pos)) return std::string();
            const int64_t P = Landed(Pos);
            return P < 0 ? std::string() : ZoneStr(P);
        }
        // A string field read wherever the relocation landed it: inline, or a back reference to the
        // same text earlier in the zone (the linker shares one string between fields: a localize
        // entry's text, a string table's cells). Empty when it resolves nowhere in this zone.
        std::string Shared(int64_t Pos) const
        {
            const int64_t P = Landed(Pos);
            return P < 0 ? std::string() : ZoneStr(P);
        }
        // Whether this XModel's own LOD0 surfaces resolve inside this zone at all (inline or a
        // same-zone back reference) - live-reader-equivalent, unlike Text()'s exact-inline gate.
        bool HasLocalMesh(int64_t ModelPos) const
        {
            constexpr int64_t Lod0At = 0x88, LodXSurfacePtrAt = 0x68;
            const int64_t LodPos = Landed(ModelPos + Lod0At);
            return LodPos >= 0 && Landed(LodPos + LodXSurfacePtrAt) >= 0;
        }

        std::string AudioFormat, ActsExe;
    public:
        DiskGame::ExportOptions Options;   // what it was opened with (the kept sound names' place)
    private:
        size_t DataDone = 0, DataCount = 0;   // ExportData's progress
    };


    void T7Zone::ExportImages(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        auto& Kt = T.Kinds[DiskGame::Kind::Image];
        std::vector<Bo3ZoneImage> Images;
        size_t WithoutPixels = 0;
        Described(Images, WithoutPixels, [&](const std::string& N) { return C.Wants(DiskGame::Kind::Image, N); });
        Counter("images_without_pixels") += WithoutPixels;
        Kt.Seen += Images.size();
        std::string Report;
        const size_t Written = Bo3WriteZoneImages(Zone(), Images, Packages(), C.KindDir(DiskGame::Kind::Image), "",
                                                  Report, [&](size_t Done, size_t Count) {
                                                      return Done < Images.size() ? C.Advance(Done, Count, Images[Done].Name) : C.Advance(Done, Count);
                                                  });
        Kt.Written += Written;
        if (const size_t At = Report.find("normals_expanded="); At != std::string::npos)
            if (const size_t N = std::strtoull(Report.c_str() + At + 17, nullptr, 10)) Counter("images_normal_expanded") += N;
        if (Written < Images.size() && !C.Cancelled())
            T.Fail(Name(), DiskGame::Kind::Image, "", std::to_string(Images.size() - Written) + " not written:" + NotWrittenWhy(Report));
    }

    // Its name follows the record, or is one the zone holds earlier (a script string, zm_temple's bricks)
    bool T7Zone::DescribeImage(int64_t Pos, Bo3ZoneImage& Image) const
    {
        const bool Follows = Marked(Pos + ImageNameAt);
        const std::string Name = Follows ? std::string() : Shared(Pos + ImageNameAt);
        if (!Follows && Name.empty()) return false;
        return Bo3DescribeZoneImage(Zone(), (size_t)Pos, Packages(), Image, fs::path(FastFilePath()).stem().string(), Name);
    }

    void T7Zone::Described(std::vector<Bo3ZoneImage>& Images, size_t& WithoutPixels,
                           const std::function<bool(const std::string&)>& Wants) const
    {
        // every image instance the walk read (zone-level and inside materials), each once
        std::set<std::string> Names;
        for (const auto& I : Walk().Instances)
        {
            if (!OwnerIs(I, "image")) continue;
            Bo3ZoneImage Image;
            if (!DescribeImage(I.Pos, Image))
            {
                WithoutPixels++;
                continue;
            }
            Image.Pos = I.Pos;
            if (Wants(Image.Name) && Names.insert(Image.Name).second) Images.push_back(std::move(Image));
        }
    }

    void T7Zone::DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
    {
        ZonekitZone::DefinesAt(Out);
        std::vector<Bo3ZoneImage> Images;
        size_t WithoutPixels = 0;
        Described(Images, WithoutPixels, [](const std::string&) { return true; });
        for (const auto& I : Images) Out.push_back({ { DiskGame::Kind::Image, I.Name }, I.Pos });
    }

    void T7Zone::Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const
    {
        // a streamed mip as its size and format make it (the size its record declares is not the
        // one its package gives); inline pixels, as many as the zone holds (all its mips). Its
        // format byte is the DXGI format (CoDRawImageTranslator::TranslateBC)
        Bo3ZoneImage Image;
        if (K != DiskGame::Kind::Image || !DescribeImage(Pos, Image))
            return;
        W = Image.PixelOffset != 0 ? DiskGame::Sizes::ImageWeight(Image.Size, Image.Width, Image.Height)
                                   : DiskGame::Sizes::ImageWeight(Image.Width, Image.Height, Image.Format, 1, 1);
    }

    void T7Zone::ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        auto& Kt = T.Kinds[DiskGame::Kind::Sound];
        std::string Report;
        std::unordered_map<uint32_t, std::string> Files;
        if (C.OnSoundHeader) T.Counters["sound_headers"] = 1;
        // The names of the entries a bank does not name, each read when first asked: this zone's own
        // aliases and the install's language zones; after the name index, the install's other zones
        Bo3SoundNames::Table Own;
        std::shared_ptr<const Bo3SoundNames::Table> Languages, Others;
        const auto NameOf = [&](uint32_t Key, bool Last) -> const std::string* {
            const auto In = [Key](const Bo3SoundNames::Table& T) {
                const auto It = T.find(Key);
                return It == T.end() ? nullptr : &It->second;
            };
            if (Last)
            {
                if (!Others) Others = SoundNames(C, false);
                return In(*Others);
            }
            if (!Languages)
            {
                SoundFileSpecs(Own);
                Languages = SoundNames(C, true);
            }
            if (const std::string* S = In(Own)) return S;
            return In(*Languages);
        };
        const size_t Written = Bo3ExportZoneSounds(FastFilePath(), C.KindDir(DiskGame::Kind::Sound), C.NameFilter,
                                                   AudioFormat, Report, SoundAliasCsv::Wanted(C) ? &Files : nullptr, C.OnSoundHeader, NameOf,
                                                   C.Only ? [&C](const std::string& N) { return C.Wants(DiskGame::Kind::Sound, N); }
                                                          : std::function<bool(const std::string&)>(),
                                                   C.Only.get(), [this] { return !WaitedOnNames; });
        // how the entries were named, as counters (sounds_named_by_bank, ..._aliases, ..._index, sounds_unnamed)
        for (const char* Key : { "named_by_bank", "named_by_aliases", "named_by_index", "unnamed", "name_collisions" })
        {
            const size_t At = Report.find(std::string("\n") + Key + "=");
            if (At != std::string::npos) Counter(std::string("sounds_") + Key) += std::strtoull(Report.c_str() + At + std::strlen(Key) + 2, nullptr, 10);
        }
        if (C.OnSoundHeader) return;   // a dry run: no file to name in an alias CSV
        Kt.Written += Written;
        Kt.Seen += Written;
        if (!SoundAliasCsv::Wanted(C)) return;
        // the zone's SndBank aliases, their file specs pointing at the files just written
        const std::string Extension = ExportWriters::SoundExtension(Bo3SoundFormat(AudioFormat), ".flac");
        SoundAliasCsv::Rows Rows;
        for (const auto& I : Walk().Instances)
            if (I.Parent < 0 && OwnerIs(I, "sound")) Bo3ReadSoundAliases(AliasView(), I.Pos, Files, Extension, Rows);
        SoundAliasCsv::Write(C, T, Name(), Rows);
    }

    // The install's sound names (Bo3SoundNames) from its language zones or its other zones: kept, or
    // read now, each zone opened alone while this zone's session is parked
    std::shared_ptr<const Bo3SoundNames::Table> T7Zone::SoundNames(const DiskGame::Context& C, bool Languages)
    {
        const std::string Dir = fs::path(FastFilePath()).parent_path().string();
        const auto* Game = DiskGame::Find("bo3");
        const std::string File = DiskGame::KeptFile(*Game, Options, Dir, Languages ? ".sndnames" : ".sndnames-zones");
        const auto Kept = Bo3SoundNames::For(
            Bo3SoundNames::Zones(Dir, Languages), File, IndexKey(),
            [this](const std::string& Zone, Bo3SoundNames::Table& Out) {
                T7Zone Z(Zone, std::string(), std::string());
                if (!Options.Profile.empty()) Z.SetProfile(Options.Profile);
                std::string Error;
                if (!Z.Open(Error)) return false;
                Z.SoundFileSpecs(Out);
                return true;
            },
            [this] { Park(); }, [this] { Resume(); },
            [&C](size_t Done, size_t Count, const std::string& Zone) { return C.Advance(Done, Count, "sound names: " + Zone); },
            Options.Indexing);
        // (an install index gathering the table: this zone is read again once it has every zone)
        if (Kept.Waiting) WaitedOnNames = true;
        if (Kept.Built)
        {
            // the run log's step from here on: the banks again, not the last zone read
            C.Advance(Kept.Zones, Kept.Zones, "sound banks");
            Counter("sound_names_zones_read") += Kept.ZonesRead;
            Counter("sound_names_zones_resumed") += Kept.Resumed;
            Counter("sound_names_zones_failed") += Kept.ZonesFailed;
            Counter("sound_names_build_ms") += (size_t)(Kept.Seconds * 1000);
        }
        Counter(Languages ? "sound_names_languages" : "sound_names_zones") = Kept.Names->size();
        return Kept.Names;
    }

    // RawFile (47) and ScriptParseTree (54, compiled GSC/CSC bytecode): a name, a size and a
    // payload, 0x18 bytes, written by Bo3WriteRawfilePayload (GSC decompiled via acts, or the bytes).
    // A Lua file is a RawFile holding Havok Script bytecode (ESC "Lua"): <name>.luac, decompiled with
    // the decompile setting on (LuaExport.h), as the other games' luafile assets.
    void T7Zone::ExportRawfiles(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        auto& Kt = T.Kinds[DiskGame::Kind::Rawfile];
        const std::string Dir = C.KindDir(DiskGame::Kind::Rawfile);
        size_t Decompiled = 0, DecompileFailed = 0, WriteFailed = 0;
        LuaScripts::Sink Lua(C, T, Name());

        std::vector<const ZoneTables::ZoneResult::Instance*> Raws;
        for (const auto& I : Walk().Instances)
            if (I.Parent < 0 && (OwnerIs(I, "rawfile") || OwnerIs(I, "scriptparsetree"))) Raws.push_back(&I);
        for (size_t N = 0; N < Raws.size(); N++)
        {
            const auto& I = *Raws[N];
            const std::string Nm = Text(I.Pos);
            if (!C.Advance(N, Raws.size(), Nm)) break;
            if (!C.Wants(DiskGame::Kind::Rawfile, Nm)) continue;
            const uint32_t Size = At<uint32_t>(Zone(), I.Pos + 0x8);
            if (Nm.empty() || !Marked(I.Pos + 0x10) || Size == 0) { Kt.References++; continue; }

            const int64_t Payload = Landed(I.Pos + 0x10);
            if (Payload < 0 || (uint64_t)Payload + Size > Zone().size())
            {
                T.Fail(Name(), DiskGame::Kind::Rawfile, Nm, "payload out of range");
                continue;
            }
            Kt.Seen++;
            const uint8_t* Bytes = Zone().data() + Payload;
            if (OwnerIs(I, "rawfile") && LuaScripts::IsBytecode(std::vector<uint8_t>(Bytes, Bytes + std::min<uint32_t>(Size, 4))))
            {
                std::string LuaName = Nm;
                std::vector<uint8_t> Code(Bytes, Bytes + Size);
                NameLua(LuaName, Code);
                for (char& Ch : LuaName)
                    if (Ch == '\\') Ch = '/';
                while (!LuaName.empty() && LuaName.front() == '/') LuaName.erase(LuaName.begin());
                const fs::path File = (fs::path(Dir) / fs::path(LuaName)).make_preferred();
                if (LuaName.empty() || LuaName.find("..") != std::string::npos) T.Fail(Name(), DiskGame::Kind::Rawfile, Nm, "write failed");
                else if (Lua.Decompiling()) Lua.Add(File, std::move(Code));
                else if (ExportWriters::WriteBytes(File, Code.data(), Code.size())) Kt.Written++;
                else T.Fail(Name(), DiskGame::Kind::Rawfile, Nm, "write failed");
                continue;
            }
            if (Bo3WriteRawfilePayload(Bytes, Size, Nm, Dir, ActsExe, Decompiled, DecompileFailed, WriteFailed))
                Kt.Written++;
            else
                T.Fail(Name(), DiskGame::Kind::Rawfile, Nm, "write failed");
        }
        if (Lua.Decompiling()) C.Advance(Raws.size(), Raws.size(), std::string("(decompiler)"));
        Lua.Finish();
        Counter("rawfiles_decompiled") += Decompiled;
        Counter("rawfiles_decompile_failed") += DecompileFailed;
        Counter("rawfiles_write_failed") += WriteFailed;
    }

    // Material (6): name, technique-set name, texture slots (Bo3WriteMaterialJson). TechniqueSet
    // accepts a resident (already-loaded) reference too; a texture slot counts as Inline only when
    // the marker is exact: a resident texture slot is an unnamed reference, not this material's own.
    void T7Zone::ExportMaterials(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        auto& Kt = T.Kinds[DiskGame::Kind::Data];
        const std::string Dir = (fs::path(C.KindDir(DiskGame::Kind::Data)) / "materials").string();
        // Not C.KindDir(Image): it creates the folder, so a run without images would report an empty
        // "images" dir as present.
        const std::string ImagesDirNoCreate = (fs::path(C.OutRoot) / DiskGame::KindFolder(DiskGame::Kind::Image)).string();
        size_t TexturesTotal = 0, TexturesResolved = 0, TexturesWithPng = 0;
        std::set<std::string> Seen;

        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "material")) continue;
            if (!C.Advance(DataDone++, DataCount)) break;
            const std::string Nm = Text(I.Pos);
            if (!C.Wants(DiskGame::Kind::Data, Nm)) continue;
            if (Nm.empty()) { Kt.References++; continue; }
            // The asset list can carry the same shared material more than once: write it once.
            if (!Seen.insert(Nm).second) { Kt.Known++; continue; }
            Kt.Seen++;

            Bo3MaterialCapture Mat;
            const uint8_t TexCount = At<uint8_t>(Zone(), I.Pos + 0x270);
            if (MarkedOrResident(I.Pos + 0x278))
            {
                const int64_t TsPos = Landed(I.Pos + 0x278);
                if (TsPos >= 0) Mat.TechniqueSetName = Text(TsPos);
            }
            if (Marked(I.Pos + 0x280))
            {
                const int64_t TexArr = Landed(I.Pos + 0x280);
                for (uint8_t Ti = 0; TexArr >= 0 && Ti < TexCount; Ti++)
                {
                    const int64_t EntryPos = TexArr + (int64_t)Ti * 0x20;
                    const uint32_t SemanticHash = At<uint32_t>(Zone(), EntryPos + 8);
                    if (Marked(EntryPos))
                    {
                        const int64_t ImgPos = Landed(EntryPos);
                        Mat.Textures.push_back({ SemanticHash, ImgPos >= 0 ? Shared(ImgPos + ImageNameAt) : std::string(), true });
                    }
                    else if (Raw(EntryPos) != 0)
                        Mat.Textures.push_back({ SemanticHash, std::string(), false });
                }
            }

            if (Bo3WriteMaterialJson(Nm, Mat, ImagesDirNoCreate, Dir, TexturesTotal, TexturesResolved, TexturesWithPng))
                Kt.Written++;
            else
                T.Fail(Name(), DiskGame::Kind::Data, Nm, "write failed");
        }
        Counter("material_textures_total") += TexturesTotal;
        Counter("material_textures_resolved") += TexturesResolved;
        Counter("material_textures_with_png") += TexturesWithPng;
    }

    // StringTable (48): Columns x Rows grid of cells, no real column names. A cell (16 bytes) is the
    // string's pointer, then the djb2 hash of the lower-case string (h = h * 33 + c from 5381): a
    // string the zone already holds (another cell, another table's) is a back reference to it, read
    // where it landed (Shared), and the hash checks each cell read.
    void T7Zone::ExportStringTables(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        auto& Kt = T.Kinds[DiskGame::Kind::Data];
        const std::string Dir = C.KindDir(DiskGame::Kind::Data);
        size_t CellsTotal = 0, HashMismatch = 0;

        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "stringtable")) continue;
            if (!C.Advance(DataDone++, DataCount)) break;
            const std::string Nm = Text(I.Pos);
            if (!C.Wants(DiskGame::Kind::Data, Nm)) continue;
            if (Nm.empty()) { Kt.References++; continue; }
            Kt.Seen++;

            Bo3StringTableCapture Cap;
            Cap.Columns = At<uint32_t>(Zone(), I.Pos + 0x8);
            Cap.Rows = At<uint32_t>(Zone(), I.Pos + 0xc);
            if (Marked(I.Pos + 0x10))
            {
                const int64_t Arr = Landed(I.Pos + 0x10);
                const uint64_t Cells = (uint64_t)Cap.Columns * Cap.Rows;
                if (Arr >= 0 && Cells <= 1u << 24)
                {
                    Cap.Cells.resize((size_t)Cells);
                    for (uint64_t Ci = 0; Ci < Cells; Ci++)
                    {
                        const int64_t Cell = Arr + (int64_t)Ci * 16;
                        Cap.Cells[(size_t)Ci] = Shared(Cell);
                        if (TableHash(Cap.Cells[(size_t)Ci]) != At<uint32_t>(Zone(), Cell + 8)) HashMismatch++;
                    }
                }
            }
            CellsTotal += Cap.Cells.size();
            if (Bo3WriteStringTableCsv(Nm, Cap, Dir)) Kt.Written++;
            else T.Fail(Name(), DiskGame::Kind::Data, Nm, "write failed");
        }
        Counter("stringtable_cells_total") += CellsTotal;
        Counter("stringtable_cells_hash_mismatch") += HashMismatch;
    }

    // StructuredTable (49): a real header row plus row/column cells (Type/Text/Number per cell). A
    // cell (24 bytes) is its type, its string's pointer at 8, its number at 0x10 and the string's
    // hash at 0x14; a header (16 bytes) the pointer and the hash at 8. Strings are read as a string
    // table's (Shared, back references included) and checked by the same hash.
    void T7Zone::ExportStructuredTables(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        auto& Kt = T.Kinds[DiskGame::Kind::Data];
        const std::string Dir = C.KindDir(DiskGame::Kind::Data);
        size_t CellsTotal = 0, HashMismatch = 0;

        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "structuredtable")) continue;
            if (!C.Advance(DataDone++, DataCount)) break;
            const std::string Nm = Text(I.Pos);
            if (!C.Wants(DiskGame::Kind::Data, Nm)) continue;
            if (Nm.empty()) { Kt.References++; continue; }
            Kt.Seen++;

            Bo3StructuredTableCapture Cap;
            Cap.CellCount = (int32_t)At<uint32_t>(Zone(), I.Pos + 0x8);
            Cap.ColumnCount = (int32_t)At<uint32_t>(Zone(), I.Pos + 0xc);
            Cap.RowCount = (int32_t)At<uint32_t>(Zone(), I.Pos + 0x10);
            if (Marked(I.Pos + 0x18) && Cap.CellCount >= 0 && Cap.CellCount <= (1 << 24))
            {
                const int64_t Arr = Landed(I.Pos + 0x18);
                if (Arr >= 0)
                {
                    Cap.Cells.resize((size_t)Cap.CellCount);
                    for (int32_t Ci = 0; Ci < Cap.CellCount; Ci++)
                    {
                        const int64_t EntryPos = Arr + (int64_t)Ci * 24;
                        auto& Cell = Cap.Cells[(size_t)Ci];
                        Cell.Type = (int32_t)At<uint32_t>(Zone(), EntryPos);
                        Cell.Number = (int32_t)At<uint32_t>(Zone(), EntryPos + 0x10);
                        Cell.Text = Shared(EntryPos + 8);
                        if (!Cell.Text.empty() && TableHash(Cell.Text) != At<uint32_t>(Zone(), EntryPos + 0x14)) HashMismatch++;
                    }
                }
            }
            if (Marked(I.Pos + 0x28) && Cap.ColumnCount >= 0 && Cap.ColumnCount <= (1 << 20))
            {
                const int64_t Arr = Landed(I.Pos + 0x28);
                if (Arr >= 0)
                {
                    Cap.Headers.resize((size_t)Cap.ColumnCount);
                    for (int32_t Hi = 0; Hi < Cap.ColumnCount; Hi++)
                    {
                        const int64_t Head = Arr + (int64_t)Hi * 16;
                        Cap.Headers[(size_t)Hi] = Shared(Head);
                        if (TableHash(Cap.Headers[(size_t)Hi]) != At<uint32_t>(Zone(), Head + 8)) HashMismatch++;
                    }
                }
            }
            CellsTotal += Cap.Cells.size();
            if (Bo3WriteStructuredTableCsv(Nm, Cap, Dir)) Kt.Written++;
            else T.Fail(Name(), DiskGame::Kind::Data, Nm, "write failed");
        }
        Counter("structuredtable_cells_total") += CellsTotal;
        Counter("structuredtable_strings_hash_mismatch") += HashMismatch;
    }

    void T7Zone::ReadDdlStructs(int64_t Arr, uint32_t Count, std::vector<Bo3DdlStructDefCapture>& Out) const
    {
        Out.resize(Count);
        for (uint32_t Si = 0; Si < Count; Si++)
        {
            const int64_t EntryPos = Arr + (int64_t)Si * 0x38;
            auto& S = Out[Si];
            S.Name = Text(EntryPos);
            const uint32_t MemberCount = At<uint32_t>(Zone(), EntryPos + 0xc);
            if (Raw(EntryPos + 0x10) != 0 && MemberCount <= 65536)
            {
                const int64_t MArr = Landed(EntryPos + 0x10);
                if (MArr >= 0)
                {
                    S.Members.resize(MemberCount);
                    for (uint32_t Mi = 0; Mi < MemberCount; Mi++)
                        S.Members[Mi].Name = Text(MArr + (int64_t)Mi * 0x48);
                }
            }
        }
    }

    void T7Zone::ReadDdlEnums(int64_t Arr, uint32_t Count, std::vector<Bo3DdlEnumDefCapture>& Out) const
    {
        Out.resize(Count);
        for (uint32_t Ei = 0; Ei < Count; Ei++)
        {
            const int64_t EntryPos = Arr + (int64_t)Ei * 0x28;
            auto& E = Out[Ei];
            E.Name = Text(EntryPos);
            const uint32_t MemberCount = At<uint32_t>(Zone(), EntryPos + 0x8);
            if (Raw(EntryPos + 0x10) != 0 && MemberCount <= 65536)
            {
                const int64_t MArr = Landed(EntryPos + 0x10);
                if (MArr >= 0)
                {
                    E.Members.resize(MemberCount);
                    for (uint32_t Mi = 0; Mi < MemberCount; Mi++)
                        E.Members[Mi] = Text(MArr + (int64_t)Mi * 8);
                }
            }
        }
    }

    // Ddl (51): a chain of struct/enum revisions (NextPtr@0x40, any real BO3 schema is 1-2 deep).
    void T7Zone::ExportDdl(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        auto& Kt = T.Kinds[DiskGame::Kind::Data];
        const std::string Dir = C.KindDir(DiskGame::Kind::Data);
        size_t StructsTotal = 0, EnumsTotal = 0;

        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "ddl")) continue;
            if (!C.Advance(DataDone++, DataCount)) break;
            const std::string Nm = Text(I.Pos);
            if (!C.Wants(DiskGame::Kind::Data, Nm)) continue;
            if (Nm.empty()) { Kt.References++; continue; }
            Kt.Seen++;

            Bo3DdlCapture Cap;
            int64_t NodePos = Raw(I.Pos + 0x8) != 0 ? Landed(I.Pos + 0x8) : -1;
            for (int Guard = 0; NodePos >= 0 && Guard < 4096; Guard++)
            {
                Cap.Chain.emplace_back();
                auto& Node = Cap.Chain.back();

                const uint32_t StructCount = At<uint32_t>(Zone(), NodePos + 0x28);
                if (Raw(NodePos + 0x20) != 0 && StructCount <= 65536)
                {
                    const int64_t Arr = Landed(NodePos + 0x20);
                    if (Arr >= 0) ReadDdlStructs(Arr, StructCount, Node.Structs);
                }
                const uint32_t EnumCount = At<uint32_t>(Zone(), NodePos + 0x38);
                if (Raw(NodePos + 0x30) != 0 && EnumCount <= 65536)
                {
                    const int64_t Arr = Landed(NodePos + 0x30);
                    if (Arr >= 0) ReadDdlEnums(Arr, EnumCount, Node.Enums);
                }
                NodePos = Raw(NodePos + 0x40) != 0 ? Landed(NodePos + 0x40) : -1;
            }

            if (Bo3WriteDdlJson(Nm, Cap, Dir, StructsTotal, EnumsTotal)) Kt.Written++;
            else T.Fail(Name(), DiskGame::Kind::Data, Nm, "write failed");
        }
        Counter("ddl_structs_total") += StructsTotal;
        Counter("ddl_enums_total") += EnumsTotal;
    }

    // The weaponstats kind: each weapon (23) as the gdt kind reads it (its GDT keys and values, HydraX's
    // layout), written as a weapon file, WEAPONFILE\<key>\<value>...: a BO3 GDT key is the field of the
    // older games' weapon files of the same name, its value in the same unit (times in seconds,
    // distances in inches; Rifling games/bo3.md proves them on the exe), so the shared weapon file table
    // reads it.
    void T7Zone::ExportWeaponStats(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        using DiskGame::Kind;
        std::vector<WeaponFiles::Weapon> Weapons;
        std::string Error;
        ForEachGdtAsset("weapon", [&](const Gdt::Type& Ty, const Gdt::Memory& M, int64_t Pos) {
            const std::string Nm = Ty.Name(M, Pos);
            if (Nm.empty() || Nm[0] == ',' || !C.Wants(Kind::WeaponStats, Nm)) return;
            Gdt::Stats S;
            std::string Text = "WEAPONFILE";
            for (auto [K, V] : Ty.Fields(M, Pos, S))
            {
                std::replace(V.begin(), V.end(), '\\', '/');   // the weapon file's separator
                Text += "\\" + K + "\\" + V;
            }
            // its attachments: the 64-entry table the weapon points at (0x38; the exe's scale getters
            // take up to 8 of them by 6-bit index, Rifling games/bo3.md), by name, space separated
            std::string List;
            const int64_t Table = M.Follow(Pos + 0x38);
            for (int I = 0; Table >= 0 && I < 64; I++)
                if (std::string A = M.AssetField(Table + 8 * I); !A.empty() && A.find_first_of(" \\") == std::string::npos)
                    List += (List.empty() ? "" : " ") + A;
            if (!List.empty()) Text += "\\attachments\\" + List;
            Weapons.push_back({ Nm, std::move(Text), {} });
        }, Error);
        // the attachments those weapons point at (attachment.gdf), each once, as attachment files
        std::set<std::string> Attachments;
        ForEachGdtAsset("attachment", [&](const Gdt::Type& Ty, const Gdt::Memory& M, int64_t Pos) {
            const std::string Nm = Ty.Name(M, Pos);
            if (Nm.empty() || Nm[0] == ',' || !Attachments.insert(Nm).second) return;
            Gdt::Stats S;
            std::string Text = "ATTACHMENTFILE";
            for (auto [K, V] : Ty.Fields(M, Pos, S))
            {
                std::replace(V.begin(), V.end(), '\\', '/');
                // (attachment.gdf spells it attachmenttype; the attachment files' field is attachmentType)
                Text += "\\" + (K == "attachmenttype" ? std::string("attachmentType") : K) + "\\" + V;
            }
            Weapons.push_back({ Nm, std::move(Text), {} });
        }, Error);
        if (!Error.empty()) T.Fail(Name(), Kind::WeaponStats, "", Error);
        std::vector<std::pair<std::string, std::string>> Texts;
        Strings(Texts);
        using WeaponFiles::Unit;
        WeaponFiles::Notes N{
            "Call of Duty: Black Ops III",
            "The display names are the localized strings of the language zones (<lang>_core_common... hold none;\n"
            "<lang>_core_patch, <lang>_zm_patch, <lang>_mp_patch... do): export them into the same --out.\n",
            "Each weapon (23) is read as the gdt kind reads it (--type gdt: HydraX's layout of the WeaponDef, the\n"
            "keys of the Mod Tools' bulletweapon.gdf), its keys taken as the fields of the older games' weapon files\n"
            "they are named like: the GDT is the Mod Tools' source of the weapon file, its times in seconds\n"
            "(milliseconds here), distances inches. Units and the damage interpolation (linear between the stops)\n"
            "are proven on BO3's executable in Rifling's games/bo3.md (fireTime, clipSize, the damage table, the\n"
            "hit locations); the other columns carry the GDT's unit by name.\n",
            { { "burst_count", "burstCount", Unit::Count },
              { "is_sniper", "isSniperWeapon", Unit::Count },
              { "segmented_reload", "segmentedReload", Unit::Count },
              { "multishot_damage_1", "multishotBaseDamage1", Unit::Count },
              { "multishot_range_1_m", "multishotBaseDamageRange1", Unit::Inches },
              { "multishot_damage_2", "multishotBaseDamage2", Unit::Count },
              { "multishot_range_2_m", "multishotBaseDamageRange2", Unit::Inches },
              { "multishot_damage_3", "multishotBaseDamage3", Unit::Count },
              { "multishot_range_3_m", "multishotBaseDamageRange3", Unit::Inches },
              { "multishot_damage_4", "multishotBaseDamage4", Unit::Count },
              { "multishot_range_4_m", "multishotBaseDamageRange4", Unit::Inches },
              { "multishot_damage_5", "multishotBaseDamage5", Unit::Count },
              { "multishot_range_5_m", "multishotBaseDamageRange5", Unit::Inches },
              { "multishot_damage_6", "multishotBaseDamage6", Unit::Count },
              { "multishot_range_6_m", "multishotBaseDamageRange6", Unit::Inches } },
            "- burst_count: burstCount, rounds a burst. is_sniper: isSniperWeapon (a sniper is weaponClass rifle with\n"
            "  it set). segmented_reload: segmentedReload, 1 for a round by round reload.\n"
            "- multishot_damage_<n> at multishot_range_<n>_m: multishotBaseDamage1-6, multishotBaseDamageRange1-6, a\n"
            "  shotgun's damage table for its pellets (inches x 0.0254).\n"
            "- ammo_count_clip_relative: in Black Ops III proven by the Mod Tools' own help (max_ammo and start_ammo\n"
            "  in magazines when it is 1, Rifling games/bo3.md).\n"
            "- weapon_attachments.csv (Black Ops III): a weapon's attachments are the 64-entry table it points at\n"
            "  (WeaponVariantDef 0x38; the exe's scale getters take up to 8 of them by 6-bit index, FUN_7ff791bca020 in\n"
            "  Rifling games/bo3.md), each an attachment asset (attachment.gdf, --type gdt). Black Ops III multiplies\n"
            "  the scales of every attachment (proven there): fire time x fireTimeScale (+0x188), clip x clipSizeScale\n"
            "  (+0x1c0, rounded), reloads x reload*TimeScale (+0x190..), each stop's range x damageRangeScale (+0x3c)\n"
            "  x damageRangeScale<n> (+0x58..), each stop's damage (int) x damageScale<n> (+0x40..): damage_<n>,\n"
            "  damage_scale_<n>, range_scale_<n>. One attachment a row. Not applied: an attachment unique's own\n"
            "  damage or hit location table (attachmentunique.gdf, --type gdt), a stackfire attachment's clipSize.\n" };
        WeaponFiles::ExportStats(Weapons, Texts, Name(), C, T, N);
    }

    void T7Zone::ExportData(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        // one progress count over the four
        DataDone = DataCount = 0;
        for (const auto& I : Walk().Instances)
            if (I.Parent < 0)
                for (const char* Type : { "material", "stringtable", "structuredtable", "ddl" })
                    if (OwnerIs(I, Type)) DataCount++;
        ExportMaterials(C, T);
        ExportStringTables(C, T);
        ExportStructuredTables(C, T);
        ExportDdl(C, T);
    }

    // The sky model's image. Its shaders (sky_latlong_hdr, sky_hdr) read it toward the view, not by
    // the model's UVs: colorMap, a panorama or a cube, times skyScale, in the unit of the map's
    // light. The view is turned by skyRotationTransition, which the game sets as it runs: taken as
    // the sun's yaw (inferred: the panoramas of the 14 maps compared have their sun near +X,
    // whatever the map's).
    // The level's cover (moss, snow: the first volume_weathergrime entity that is enabled and names its maps, the
    // whole level's; the others only clear a place of it) given to the materials whose shader lays it: its three
    // maps under the names that shader has for them, and its direction and tint after the techniques' constants.
    // The direction is the entity's pitch and yaw as the exe turns them into its weatherVector (0x7ff627863e18:
    // cos pitch cos yaw, cos pitch sin yaw, sin pitch).
    void AddWeather(Maps::MapScene& Scene)
    {
        std::vector<Maps::Entity> Ents;
        if (Scene.MapEnts.find("volume_weathergrime") == std::string::npos || !Maps::ParseEntities(Scene.MapEnts, Ents)) return;
        const auto Value = [](const Maps::Entity& E, const char* K) { const auto It = E.find(K); return It == E.end() ? std::string() : It->second; };
        const auto Volume = std::find_if(Ents.begin(), Ents.end(), [&](const Maps::Entity& E) {
            return Value(E, "classname") == "volume_weathergrime" && Value(E, "enabled") == "1" && !Value(E, "weatherColorMap").empty();
        });
        if (Volume == Ents.end()) return;
        constexpr float Radian = 3.14159265f / 180;
        const float Pitch = std::strtof(Value(*Volume, "weatherPitch").c_str(), nullptr) * Radian, Yaw = std::strtof(Value(*Volume, "weatherYaw").c_str(), nullptr) * Radian;
        float Level[6] = { std::cos(Pitch) * std::cos(Yaw), std::cos(Pitch) * std::sin(Yaw), std::sin(Pitch), 1, 1, 1 };
        if (const std::string Tint = Value(*Volume, "weatherTint"); !Tint.empty())
        {
            std::istringstream In(Tint);
            In >> Level[3] >> Level[4] >> Level[5];
        }
        for (auto& [Name, M] : Scene.Materials)
        {
            const std::string Techset = !M.Techset.empty() && M.Techset[0] == ',' ? M.Techset.substr(1) : M.Techset;
            const Materials::Recipe* R = Materials::SurfaceRecipe("t7", Techset);
            if (R == nullptr || R->count("s_cover_color") == 0 || M.Constants.size() != 12) continue;
            for (const auto& [Slot, Key] : { std::pair("s_cover_color", "weatherColorMap"), { "s_cover_gloss", "weatherGlossMap" }, { "s_cover_normal", "weatherNormalMap" } })
                if (const std::string Image = Value(*Volume, Key); !Image.empty() && R->count(Slot) != 0)
                {
                    M.Textures.push_back({ (uint32_t)std::stoul(R->at(Slot), nullptr, 16), Image });
                    Scene.Images[Image];
                }
            const auto* Bytes = reinterpret_cast<const uint8_t*>(Level);
            M.Constants.emplace_back(Bytes, Bytes + sizeof(Level));
        }
    }

    void T7Zone::CompleteMapMaterials(Maps::MapScene& Scene)
    {
        AddWeather(Scene);
        const auto Model = Scene.Models.find(Scene.Sky.Model);
        if (Scene.Sky.Model.empty() || Model == Scene.Models.end()) return;
        for (const auto& Surface : Model->second.Surfaces)
        {
            const auto M = Scene.Materials.find(Surface.Material);
            if (M == Scene.Materials.end() || M->second.ColorMap.empty()) continue;
            std::string Techset = M->second.Techset;
            if (!Techset.empty() && Techset[0] == ',') Techset.erase(0, 1);   // another zone's
            const Materials::Recipe* R = Materials::ShadingRecipe("t7", Techset);
            if (R == nullptr || R->count("sky_scale") == 0) continue;
            const size_t Technique = (size_t)std::stoul(R->at("sky_technique"));
            if (Technique >= M->second.Constants.size()) continue;
            const float Scale = Materials::RecipeFloat(*R, "sky_scale", M->second.Constants[Technique], 0, 0.0f);
            if (Scale <= 0) continue;   // a black sky: nothing to show
            Maps::SkyLook& Look = Scene.Sky.Look;
            Look.Mapping = R->at("sky_mapping") == "latlong" ? Maps::SkyMapping::LatLong : Maps::SkyMapping::Cube;
            Look.Scale = Scale;
            Look.OfModel = true;
            Scene.Sky.Image = M->second.ColorMap;
            return;
        }
    }

    // GfxWorld (gfx_map, 0x2040; the t7 table): the surface count at 0x18, GfxWorldDraw at 0x258
    // (vertex count at 0x268, the two vertex streams at 0x270 and 0x288, u16 indices at 0x2a0),
    // the brush models at 0x2b8 (64 bytes) and GfxWorldDpvsStatic at 0x2f8 (surfaces at 0x430,
    // static model instances at 0x438, 0x98 each, their count at 0x2fc).
    constexpr int64_t WorldName = 0, WorldBaseName = 8, WorldSurfaceCount = 0x18;
    constexpr int64_t WorldVertexCount = 0x268, WorldPositions = 0x270, WorldVertexData = 0x288;
    constexpr int64_t WorldIndexCount = 0x298, WorldIndices = 0x2a0, WorldModelCount = 0x2b0, WorldModels = 0x2b8;
    constexpr int64_t WorldSurfaces = 0x430, WorldSModelCount = 0x2fc, WorldSModels = 0x438, SModelSize = 0x98, SModelModel = 0x58;
    // ComWorld: primary lights (564 bytes each); clipMap_t: two dynamic entity lists (0x98 each)
    constexpr int64_t ComLightCount = 0xc, ComLights = 0x10;
    // The lighting states (0x11b8 each, t7 table f13fe860): four 0xf4-byte records whose sky model
    // is an inline name at 0x6c.
    constexpr int64_t WorldStateCount = 0xe8, WorldStates = 0xf0, StateSkyName = 0x6c, StateSkyStride = 0xf4;
    constexpr int64_t ClipDynCount = 0x1ba, ClipDyns = 0x1c8, DynSize = 0x98;

    // What the game reads of the brush models as a level loads (a ported usermap crashed there,
    // reading a brush model's surfaces out of the table), as counters: each one's surfaces inside
    // the world's, each entity's "*N" a brush model the world has (ClipModels: the clip map's
    // count, which should be the same). A built usermap's zone checked so needs no game run.
    void T7Zone::CheckBrushModels(const Maps::MapScene& Scene, const Maps::WorldLayout& L, uint32_t ClipModels)
    {
        const auto& Img = Image();
        Counter("map_brush_models") += L.BrushCount;
        Counter("map_brush_models_clip") += ClipModels;
        for (uint32_t B = 0; L.Brushes >= 0 && B < L.BrushCount; B++)
        {
            const int64_t Brush = L.Brushes + (int64_t)B * L.BrushSize;
            const uint64_t First = At<uint32_t>(Img, Brush + L.FirstSurface), Count = At<uint32_t>(Img, Brush + L.SurfaceCountAt);
            if (Count > 0 && First + Count > L.SurfaceCount) Counter("map_brush_models_surfaces_outside")++;
        }
        const std::regex Ref(R"re("model"\s+"\*(\d+)")re");
        for (std::sregex_iterator It(Scene.MapEnts.begin(), Scene.MapEnts.end(), Ref), End; It != End; ++It)
        {
            const unsigned long N = std::stoul((*It)[1].str());
            Counter("map_ents_brush_model_refs")++;
            if (N >= L.BrushCount) Counter("map_ents_brush_model_refs_outside")++;
            if (N >= ClipModels) Counter("map_ents_brush_model_refs_outside_clip")++;
        }
    }

    // The texels of the first image of the material the pointer field at Field names (its map's colour table, RGB10A2)
    bool T7Zone::ColorTableAt(int64_t Field, std::string& Material, std::string& Image, uint32_t& Width, uint32_t& Height, std::vector<uint32_t>& Texels)
    {
        constexpr uint8_t Rgb10A2 = 24;   // DXGI_FORMAT_R10G10B10A2_UNORM
        const uint64_t Address = PointerAt(Field);
        if (Off(Address) < 0) return false;
        const XMaterial_t M = GameBlackOps3::ReadXMaterial(Address);
        Material = M.MaterialName;
        Bo3ZoneImage I;
        const int64_t Pos = M.Images.empty() ? -1 : Off(M.Images[0].ImagePtr);
        if (Pos < 0 || !DescribeImage(Pos, I) || I.Format != Rgb10A2) return false;
        const uint64_t Bytes = (uint64_t)I.Width * I.Height * 4;
        if (Bytes == 0 || I.Size < Bytes) return false;
        Texels.resize((size_t)(Bytes / 4));
        if (I.PixelOffset != 0)
        {
            if (I.PixelOffset + Bytes > Zone().size()) return false;
            std::memcpy(Texels.data(), Zone().data() + I.PixelOffset, (size_t)Bytes);
        }
        else
        {
            uint32_t Got = 0;
            const auto Data = Packages().ExtractPackageObject(I.Hash, (int32_t)I.Size, Got);
            if (!Data || Got < Bytes) return false;
            std::memcpy(Texels.data(), Data.get(), (size_t)Bytes);
        }
        Image = I.Name, Width = I.Width, Height = I.Height;
        return true;
    }

    // What the source held each surface as, by its flags (+0x50) and decal layer (+0x51, its number + 1).
    // Measured on zm_factory's triangles that are a triangle of the mod tools' zm_giant.map (251 441):
    // 0x08 and 0x10 a brush's side or a mesh, 0x10 alone a decal, 0x80 a mesh or a brush that collides.
    static void SourceSurfaces(ByteView Img, const Maps::WorldLayout& L, std::vector<Maps::WorldSurface>& Out)
    {
        using Kind = Maps::WorldSurface::Kind;
        if (L.Surfaces < 0) return;
        Out.resize(L.SurfaceCount);
        for (uint32_t S = 0; S < L.SurfaceCount; S++)
        {
            const int64_t At0 = L.Surfaces + (int64_t)S * L.SurfaceSize;
            const uint8_t Flags = ExportNaming::At<uint8_t>(Img, At0 + 0x50), Sort = ExportNaming::At<uint8_t>(Img, At0 + 0x51);
            Out[S].Was = (Flags & 0x18) == 0x18 ? Kind::BrushFace : (Flags & 0x10) || Sort ? Kind::Decal : Kind::Patch;
            Out[S].Collides = (Flags & 0x80) != 0;
            Treyarch::SetDecalLayer(Out[S], Sort);
        }
    }

    bool T7Zone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
    {
        const int64_t World = Root("gfx_map");
        if (World < 0) return false;
        const auto& Img = Image();
        Scene.Name = StringAt(At<uint64_t>(Img, World + WorldBaseName));
        if (Scene.Name.empty()) Scene.Name = StringAt(At<uint64_t>(Img, World + WorldName));
        if (Scene.Name.empty()) Scene.Name = Name();
        const auto Model = [this](uint64_t Address) { return ModelAt(Address); };
        FILE* Dbg = Maps::DebugFile();

        // ---- world: surfaces give their first vertex as a byte offset into the 12-byte positions
        // (at 12), their triangle count at 42 and first index at 44; brushes their surface count
        // at 56 and first surface at 60.
        const uint32_t VertexCount = At<uint32_t>(Img, World + WorldVertexCount);
        const int64_t Positions = Off(At<uint64_t>(Img, World + WorldPositions)), Data = Off(At<uint64_t>(Img, World + WorldVertexData));
        Maps::WorldLayout L;
        L.Image = &Img;
        L.Surfaces = Off(At<uint64_t>(Img, World + WorldSurfaces));
        L.SurfaceCount = At<uint32_t>(Img, World + WorldSurfaceCount);
        L.Brushes = Off(At<uint64_t>(Img, World + WorldModels));
        L.BrushCount = At<uint32_t>(Img, World + WorldModelCount);
        L.Indices = Off(At<uint64_t>(Img, World + WorldIndices));
        L.IndexCount = At<uint32_t>(Img, World + WorldIndexCount);
        L.SurfaceSize = Treyarch::SurfaceSize, L.FirstVertex = 12, L.FirstVertexUnit = 12, L.TriCount = 42, L.BaseIndex = 44;
        L.Material = Treyarch::SurfaceMaterial;
        L.BrushSize = 64, L.FirstSurface = 60, L.SurfaceCountAt = 56;
        if (Dbg)
            std::fprintf(Dbg, "[map] %s vertices %u at %llx/%llx indices %u at %llx surfaces %u at %llx brushes %u at %llx\n",
                         Scene.Name.c_str(), VertexCount, (long long)Positions, (long long)Data, L.IndexCount, (long long)L.Indices,
                         L.SurfaceCount, (long long)L.Surfaces, L.BrushCount, (long long)L.Brushes);
        const auto MaterialOf = [&](uint64_t Address) {
            return Off(Address) < 0 ? std::string() : Maps::AddMaterial(Scene, GameBlackOps3::ReadXMaterial(Address));
        };
        const auto Undrawn = Treyarch::UndrawnSurfaces(L, [&](uint64_t Address) { return Off(Address) < 0 || MaterialDrawn(GameBlackOps3::ReadXMaterial(Address)); });
        if (!Undrawn.empty()) Counter("map_surfaces_undrawn") += Undrawn.size();
        L.Skip = &Undrawn;
        L.Sources = true;
        SourceSurfaces(Img, L, Scene.WorldSurfaces);
        if (const size_t Bad = Maps::AddWorld(Scene, L, Treyarch::WorldVertices(Img, Positions, Data, VertexCount), MaterialOf))
            Counter("map_triangles_unread") += Bad;

        AddStaticModels(Scene, Models, Off(At<uint64_t>(Img, World + WorldSModels)),
                        At<uint32_t>(Img, World + WorldSModelCount), SModelSize, SModelModel);

        // ---- dynamic entities (the clip map's two lists), primary lights and the entity string
        if (const int64_t Clip = Root("col_map"); Clip >= 0)
            for (int List = 0; List < 2; List++)
                Treyarch::DynamicEntities(Img, Off(At<uint64_t>(Img, Clip + ClipDyns + List * 8)), At<uint16_t>(Img, Clip + ClipDynCount + List * 2),
                                          DynSize, "dynent_" + std::to_string(List) + "_", Model, Scene, Models);
        if (const int64_t Com = Root("com_map"); Com >= 0)
            Treyarch::Lights(Img, Off(At<uint64_t>(Img, Com + ComLights)), At<uint32_t>(Img, Com + ComLightCount),
                             { .Size = 564, .Color = 88, .Dir = 156, .CosHalfFov = 268, .Radius = 108, .ShadowQuality = 132,
                               .Unit = Maps::CandelaAtOneInch, .GivenAt = 84, .Falloff = 104, .Superellipse = 280 }, Scene);
        AddMapEnts(Scene);
        if (const size_t Left = Treyarch::PlaceBrushModels(Scene)) Counter("map_brushmodels_unplaced") += Left;
        // clipMap_t's brushes (the t7 tables' col_map):
        // the world's ClipInfo at 0x10 (0x90: ClipMaterial 0x10 at 0x10/0x18, name, surface 8, contents
        // 0xc; leaf brush nodes 0x30/0x38, 0x18 each; brushes u16 0x70, records 0x78); cbrush_t 0x70
        // (mins, contents 0xc, maxs 0x10, numsides 0x1c, sides 0x20, axial cflags 0x28 and sflags
        // 0x40); cbrushside_t 0x10 (plane, cflags 8, sflags 0xc); brush models 0x120/0x128, cmodel_t
        // 0x60: a ClipInfo pointer at 0x20 (null in the zones seen), its leaf (0x28) leafBrushNode at 0x50
        {
            Maps::ClipLayout C;
            C.InfoAt = 0x10;
            C.Info.MaterialCount = 0x10, C.Info.Materials = 0x18, C.Info.BrushCount = 0x70, C.Info.Brushes = 0x78;
            C.Info.LeafBrushNodeCount = 0x30, C.Info.LeafBrushNodes = 0x38;
            C.MaterialSize = 0x10, C.MaterialName = 0, C.MaterialSurface = 8, C.MaterialContents = 0xc;
            C.BrushSize = 0x70, C.BrushMins = 0, C.BrushContents = 0xc, C.BrushMaxs = 0x10, C.BrushSideCount = 0x1c, C.BrushSides = 0x20;
            C.AxialContents = 0x28, C.AxialSurface = 0x40;
            C.SideSize = 0x10, C.SidePlane = 0, C.SideContents = 8, C.SideSurface = 0xc;
            C.ModelCount = 0x120, C.Models = 0x128, C.ModelSize = 0x60, C.ModelInfo = 0x20, C.ModelLeafBrushNode = 0x50;
            C.NodeSize = 0x18;
            C.VertexCount = 0xd8, C.Vertices = 0xe0, C.TriangleCount = 0xe8, C.Triangles = 0xf0, C.TriangleIndexBytes = 4;
            // the triangles' materials: CollisionPartition 0x10 (u8 triCount, firstTri 4), the AABB tree (0x20)
            C.PartitionCount = 0x100, C.Partitions = 0x108, C.PartitionSize = 0x10, C.AabbCount = 0x110, C.Aabbs = 0x118;
            AddCollision(Scene, { "col_map" }, C);
            AddTriggers(Scene, 0x18);   // MapEnts' MapTriggers
            const int64_t Clip = Root("col_map");
            CheckBrushModels(Scene, L, Clip >= 0 ? At<uint32_t>(Img, Clip + C.ModelCount) : 0);
        }

        // ---- the navigation assets' buffers, kept raw for the navmesh writer (Maps::NavBuffer):
        // navmesh (0x68) and navvolume (0x48), after the name pointer {u32 byte count, pointer}
        // pairs from 0x8, six and four of them: Havok hk_2014.2.0-r1 packfiles, in metres
        Scene.NavigationScale = 1.0f / 0.0254f;
        AddNavigation(Scene, "navmesh", 6, 0x8, 8, 0x10);
        AddNavigation(Scene, "navvolume", 4, 0x8, 8, 0x10);

        // ---- the baked lighting (probe volumes and reflection probes), read when map_lighting asks
        Packages();
        const Treyarch::ProbeLight::Source Light{ Img, [this](int64_t Field) { return Off(PointerAt(Field)); },
            [Cache = HeldPackages, Stem = fs::path(FastFilePath()).stem().string()](const std::string& Image, uint64_t, uint64_t Bytes, std::string& Why) {
                XPAKCache::NamedObject Named;
                std::unique_ptr<uint8_t[]> Data;
                if (!Cache || !Cache->FindNamed(Image, Stem, Named))
                {
                    Why = "no package names " + Image;
                    return Data;
                }
                uint32_t Got = 0;
                Data = Cache->ExtractPackageObject(Named.Key, (int32_t)Bytes, Got);
                if (Data && Got == Bytes) return Data;
                Why = Image + ": " + std::to_string(Got) + " bytes read of " + std::to_string(Bytes);
                return std::unique_ptr<uint8_t[]>();
            } };
        Scene.Lighting = Treyarch::ProbeLight::Read(Treyarch::ProbeLight::BlackOps3, Light, World, Scene.MapEnts);
        const int LightState = Scene.Lighting ? Scene.Lighting->State() : 0;
        // ---- the sky: the one the lighting state shown names, else the first named, a model of this zone found by name
        const int64_t State = Off(At<uint64_t>(Img, World + WorldStates));
        for (int K = 0; State >= 0 && At<uint32_t>(Img, World + WorldStateCount) > 0 && K < 4 && Scene.Sky.Model.empty(); K++)
            Scene.Sky.Model = Maps::InlineName(Img, State + StateSkyName + (LightState + K) % 4 * StateSkyStride, 64);
        if (!Scene.Sky.Model.empty())
            for (const auto& I : Walk().Instances)
                if (I.Parent < 0 && OwnerIs(I, ModelType()) && ModelAt(VirtualGameSession::Base + I.Pos) == Scene.Sky.Model)
                {
                    Models.emplace(Scene.Sky.Model, VirtualGameSession::Base + I.Pos);
                    break;
                }

        // ---- the sun (its direct light, which the probes leave out): the import script's sun lamp
        Treyarch::ProbeLight::Sun(Treyarch::ProbeLight::BlackOps3, Light, World, LightState, Scene.Sky);
        if (Scene.Sky.SunBrightness <= 0.0f) Scene.Sky.SunBrightness = Treyarch::UsualSun;
        // ---- what the map stores of its light and post, for the lighting state exported (its sun too, when another than
        // the one above), its reflection probes' records among it
        const Bo3MapLook::Source LookFrom{ Img, Light.Follow,
            [this](int64_t Field, std::string& Material, std::string& Image, uint32_t& Width, uint32_t& Height, std::vector<uint32_t>& Texels) {
                return ColorTableAt(Field, Material, Image, Width, Height, Texels);
            } };
        Scene.LookOf = [this, LookFrom, Light, World, LightState, Lighting = Scene.Lighting](Maps::MapScene& To, int Asked, bool Images) {
            const int Shown = Asked < 0 ? LightState : Asked;
            if (Shown != LightState) Treyarch::ProbeLight::Sun(Treyarch::ProbeLight::BlackOps3, Light, World, Shown, To.Sky);
            Bo3MapLook::Read(LookFrom, World, Shown, To, Images);
            if (Lighting) Lighting->Reflections(To.Look.Probes, Images);
        };
        // ---- its Radiant source's entities, for a .map
        Scene.SourceOf = [this, World, Ents = Scene.MapEnts]() {
            const ByteView& From = Image();
            const auto Follow = [this](int64_t Field) { return Off(PointerAt(Field)); };
            const auto Material = [this](int64_t Field) {
                const uint64_t Address = PointerAt(Field);
                return Off(Address) < 0 ? std::string() : GameBlackOps3::ReadXMaterial(Address).MaterialName;
            };
            return Bo3MapEntities::Read({ From, Follow, Material, &Slots }, World, Root("com_map"), Root("col_map"), Ents);
        };
        if (Scene.Lighting) Scene.Images["$env_brdf_generic"];   // the table the game's reflections are weighed by (core_gfx's)
        Treyarch::Decals(Img, World, { .Count = 0x5c8, .List = 0x5d0, .Size = 0xb8, .Axis = 0, .Half = 0x60, .Feather = 0x6c, .Reveal = 0x78, .Uv = 0x88, .Placed = true,
                                       .Facing = -1, .Material = 0x98, .Paint = 0x5d8, .PaintPixels = 0xd8, .PaintWidth = 0xc0 },
                         [this](int64_t P) { return PointerAt(P); }, [this](uint64_t A) { return Off(A); },
                         [&](uint64_t Address) { return Off(Address) < 0 ? std::string() : Treyarch::DecalMaterial(Scene, GameBlackOps3::ReadXMaterial(Address)); }, Scene);

        // ---- the models the entities name and no placement holds (a script_model: Nacht's help room
        // door, its debris couches, the radio), this zone's: exported with the placed ones, for the
        // entities that name them (a Radiant .map keeps such an entity only with its model)
        std::vector<Maps::Entity> Ents;
        if (!Scene.MapEnts.empty() && Maps::ParseEntities(Scene.MapEnts, Ents))
        {
            std::set<std::string> Named;
            for (const auto& E : Ents)
                if (const auto M = E.find("model"); M != E.end() && !M->second.empty() && M->second[0] != '*' && M->second[0] != '?' &&
                                                    !Models.count(M->second))
                    Named.insert(M->second);
            for (const auto& I : Walk().Instances)
            {
                if (Named.empty()) break;
                if (I.Parent >= 0 || !OwnerIs(I, ModelType())) continue;
                const std::string Name = ModelAt(VirtualGameSession::Base + I.Pos);
                if (Named.erase(Name) == 0) continue;
                Models.emplace(Name, VirtualGameSession::Base + I.Pos);
                Counter("map_entity_models")++;
            }
            Counter("map_entity_models_elsewhere") += Named.size();
        }
        return true;
    }

    // A package (.xpak) given as the zone: the images its own index names, their data in it or in
    // another package of its folder (Bo3DescribePackageImages; most packages are an index only, the
    // data in initial.xpak, mp_initial.xpak...). What a zone does not hold: a 2D interface image
    // only Lua and the string tables name (t7_callingcard_zm_samantha_house, base_patch_tu15.xpak).
    class T7PackageZone final : public DiskGame::IDiskZone
    {
    public:
        explicit T7PackageZone(const std::string& Path) : File(Path), ZoneName(fs::path(Path).filename().string())
        {
            // a package holds images only: nothing of the game's other kinds is in it
            for (const DiskGame::Kind K : DiskGame::AllKinds())
                Exports(K, [](const DiskGame::Context&, DiskGame::Totals&) {});
            Exports(DiskGame::Kind::Image, [this](const DiskGame::Context& C, DiskGame::Totals& T) { ExportImages(C, T); });
        }
        void Open()
        {
            Packages = PackagesFor(File);
            Images = Bo3DescribePackageImages(*Packages, File, Unread);
        }
        const std::string& Name() const override { return ZoneName; }
        bool WalkedToEnd() const override { return true; }
        void Defines(std::vector<DiskGame::AssetId>& Out) const override
        {
            for (const auto& I : Images) Out.push_back({ DiskGame::Kind::Image, I.Name });
        }
        void Weighs(std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out) const override
        {
            for (const auto& I : Images)
                Out.push_back({ { DiskGame::Kind::Image, I.Name }, DiskGame::Sizes::ImageWeight(I.Width, I.Height, I.Format, I.Levels, 1) });
        }

    private:
        void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T)
        {
            auto& Kt = T.Kinds[DiskGame::Kind::Image];
            std::vector<Bo3ZoneImage> Wanted;
            for (const auto& I : Images)
                if (C.Wants(DiskGame::Kind::Image, I.Name)) Wanted.push_back(I);
            T.Counters["package_images_named"] += Images.size();
            T.Counters["package_images_unread"] += Unread;
            Kt.Seen += Wanted.size();
            std::string Report;
            const size_t Written = Bo3WriteZoneImages(ByteView(), Wanted, *Packages, C.KindDir(DiskGame::Kind::Image), "", Report,
                                                      [&](size_t Done, size_t Count) {
                                                          return Done < Wanted.size() ? C.Advance(Done, Count, Wanted[Done].Name) : C.Advance(Done, Count);
                                                      });
            Kt.Written += Written;
            if (Written < Wanted.size() && !C.Cancelled())
                T.Fail(Name(), DiskGame::Kind::Image, "", std::to_string(Wanted.size() - Written) + " not written:" + NotWrittenWhy(Report));
        }

        std::string File, ZoneName;
        std::shared_ptr<XPAKCache> Packages;   // its folder's (PackagesFor)
        std::vector<Bo3ZoneImage> Images;
        size_t Unread = 0;
    };

    class T7Game final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "bo3"; }
        const char* Title() const override { return "Call of Duty: Black Ops III"; }
        const char* Engine() const override { return "T7"; }
        std::vector<std::string> Aliases() const override { return { "t7" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override
        {
            return std::make_unique<T7Zone>(std::string(), std::string(), std::string());
        }
        // the patch's strings: multiplayer maps by MPUI_ or their DLC's (mp_biodome "Aquarium",
        // mp_aerospace DLC2_ "Spire"), the campaign by CPUI_, zombies by their DLC's, ZMUI_ or
        // MPUI_ (zm_factory "The Giant"); many keys have no text in this build
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming{
                { "??_core_patch", "??_mp_patch", "??_zm_patch", "??_cp_patch" },
                { { "mp_*", { "MPUI_{REST}", "DLC1_{REST}", "DLC2_{REST}", "DLC3_{REST}", "DLC4_{REST}" } },
                  { "cp_*", { "CPUI_{NAME}" } },
                  { "zm_*", { "DLC5_{REST}", "DLC4_{REST}", "DLC3_{REST}", "DLC2_{REST}", "DLC1_{REST}", "ZMUI_{REST}",
                              "MPUI_{REST}", "DLC5_PRESENCE_{NAME}", "PLAYLIST_CATEGORY_{NAME}" } } } };
            return &Naming;
        }

        // the anims' AI types, scenes, barriers, weapons and player bodies (Bo3AnimOwners.h)
        std::vector<std::string> AnimOwnerDocuments() const override { return Bo3AnimOwners::Documents(); }
        // the char_heads setting (its zones' CharacterHeads), map_lighting and map_lighting_state (the maps' probe
        // volumes, Treyarch::ProbeLight; Hidden: the GUI always bakes state 0, the command line's --map-lighting chooses)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads, DiskGame::ModelHitboxes, DiskGame::MapLighting, DiskGame::MapLightingState };
            return Own;
        }
        void AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            Bo3AnimOwners::Fill(*this, Options, Zones, Out);
        }

        // The sound name tables (Bo3SoundNames) recorded from the zones the install index opens, each
        // zone's specs as it has it open: no zone opened a second time for them. A zone's sounds that
        // asked for a table meanwhile (cp_common, mp_common) are weighed again once all are recorded.
        class SoundNamesRide final : public IndexRide
        {
        public:
            SoundNamesRide(const IDiskGame& G, DiskGame::ExportOptions O) : Game(G), Options(std::move(O)) { Bo3SoundNames::Gathering(true); }
            ~SoundNamesRide() override { Finished(); }
            void Opened(const DiskGame::IDiskZone& Zone) override
            {
                const auto* Z = dynamic_cast<const T7Zone*>(&Zone);
                if (Z == nullptr || Z->OpenedPartially()) return;
                const fs::path Path(Z->ZoneFile());
                const std::string Dir = Path.parent_path().string();
                int Of = -1;   // the table it is part of: 1 the languages', 0 the other zones', -1 none
                {
                    const std::lock_guard<std::mutex> G(Lock);
                    if (Over) return;
                    auto& Sets = Dirs[ExportNaming::Lower(Dir)];
                    if (Sets.empty())
                        for (const bool Languages : { false, true })
                            for (const auto& F : Bo3SoundNames::Zones(Dir, Languages))
                                Sets[ExportNaming::Lower(fs::path(F).filename().string())] = Languages ? 1 : 0;
                    if (const auto It = Sets.find(ExportNaming::Lower(Path.filename().string())); It != Sets.end()) Of = It->second;
                }
                if (Of < 0) return;
                Bo3SoundNames::Table Names;
                Z->SoundFileSpecs(Names);
                Bo3SoundNames::Record(DiskGame::KeptFile(Game, Options, Dir, Of ? ".sndnames" : ".sndnames-zones"), Z->IndexKey(), Path.string(), Names);
            }
            void Finished() override
            {
                const std::lock_guard<std::mutex> G(Lock);
                if (Over) return;
                Over = true;
                Bo3SoundNames::Gathering(false);
            }

        private:
            const IDiskGame& Game;
            const DiskGame::ExportOptions Options;
            std::mutex Lock;
            bool Over = false;
            std::map<std::string, std::map<std::string, int>> Dirs;   // folder -> its zones' file names -> table
        };
        std::unique_ptr<IndexRide> IndexRides(const std::string&, const DiskGame::ExportOptions& Options) const override
        {
            return std::make_unique<SoundNamesRide>(*this, Options);
        }
        // its zones open on the index's workers: before its session a zone only decompresses its fast
        // file and is walked (ZonekitZone); its weights (the packages beside it) and its sounds' dry
        // run (the banks beside it, under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options,
                                                  std::string& Error) const override
        {
            if (ExportNaming::Lower(fs::path(Path).extension().string()) == ".xpak")
            {
                auto Package = std::make_unique<T7PackageZone>(Path);
                Package->Open();
                return Package;
            }
            auto Zone = std::make_unique<T7Zone>(Path, Options.AudioFormat, Options.ActsExe);
            if (!Options.Profile.empty()) Zone->SetProfile(Options.Profile);
            Zone->Options = Options;
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }
    };

    const T7Game TheGame;
    const DiskGame::Registration Registered(TheGame);
}
