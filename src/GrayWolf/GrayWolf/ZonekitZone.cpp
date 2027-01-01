#include "stdafx.h"

#include "ZonekitZone.h"
#include "DiskGameSizes.h"
#include "ResumeIndex.h"
#include "MapSceneExport.h"
#include "MapDecals.h"
#include "MapMaterials.h"
#include "MapSky.h"

#include "CoDAssets.h"
#include "SettingsManager.h"
#include "KeptSounds.h"
#include "StageClock.h"
#include "Sound.h"
#include "EffectFiles.h"
#include "ExportNaming.h"
#include "FastFile.h"
#include "PackedZones.h"
#include "MapSceneWriter.h"
#include "MapGlbWriter.h"
#include "MapLive.h"
#include "MapSplines.h"
#include "Games/Common/MeshDecode.h"
#include "LiveExport.h"
#include "SettingsManager.h"
#include "MaterialDescription.h"
#include "ModelImages.h"
#include "Gdt.h"
#include "CharacterHeads.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

ZonekitZone::ZonekitZone(std::string FastFilePath)
    : Path(std::move(FastFilePath)), ZoneName(fs::path(Path).stem().string())
{
    using namespace DiskGame;
    Exports(Kind::Model, [this](const Context& C, Totals& T) { ExportLive(Kind::Model, ModelType(), C, T); });
    Exports(Kind::Anim, [this](const Context& C, Totals& T) { ExportLive(Kind::Anim, AnimType(), C, T); });
    Exports(Kind::Localize, [this](const Context& C, Totals& T) { ExportLocalize(C, T); });
}

ZonekitZone* ZonekitZone::Serving = nullptr;

ZonekitZone::~ZonekitZone() = default;

std::vector<std::string> ZonekitZone::InlineStrings(ByteView Z, int64_t First, uint64_t Count, int SlotSize,
                                                    uint64_t Marker)
{
    std::vector<std::string> Out((size_t)Count);
    int64_t Text = First + (int64_t)Count * SlotSize;
    for (uint64_t K = 0; K < Count; K++)
    {
        const int64_t Slot = First + (int64_t)K * SlotSize;
        if ((SlotSize == 4 ? At<uint32_t>(Z, Slot) : At<uint64_t>(Z, Slot)) != Marker) continue;
        std::string S;
        while (Text < (int64_t)Z.size() && Z[(size_t)Text]) S.push_back((char)Z[(size_t)Text++]);
        Text++;
        Out[(size_t)K] = std::move(S);
    }
    return Out;
}

namespace
{
    class Shared final : public CoDPackageCache
    {
    public:
        explicit Shared(std::shared_ptr<CoDPackageCache> P) : Inner(std::move(P)) { SetLoadedState(); }
        std::unique_ptr<uint8_t[]> ExtractPackageObject(uint64_t CacheID, uint32_t& ResultSize) override
        {
            return Inner->ExtractPackageObject(CacheID, ResultSize);
        }
        uint64_t HashPackageID(const std::string& Value) override { return Inner->HashPackageID(Value); }

    private:
        std::shared_ptr<CoDPackageCache> Inner;
    };
}

std::shared_ptr<CoDPackageCache> ZonekitZone::SharedPackages(std::shared_ptr<CoDPackageCache> Packages)
{
    return std::make_shared<Shared>(std::move(Packages));
}

void ZonekitZone::ServePackages(bool On, const std::function<std::shared_ptr<CoDPackageCache>()>& Make)
{
    if (On == ServedPackages.has_value()) return;
    if (On) ServedPackages.emplace(CoDAssets::GamePackageCache, Make());
    else ServedPackages.reset();
}

void ZonekitZone::BeginServing()
{
    ServingThis.emplace(Serving, this);
    if (Held) ServePackages(true, [this] { return Held; });
}

std::string ZonekitZone::SlotString(uint64_t Index)
{
    return VirtualGameSession::SlotString(Serving ? &Serving->Slots : nullptr, Index);
}

namespace
{
    // An image sink's files not written, one failure each by its file's name; those it cannot
    // name (a link to an identical image's file not made, the image not read again) together
    void FailUnwritten(DiskGame::Totals& T, const std::string& Zone, const ExportWriters::ImageSinkStats& W, size_t Missing)
    {
        std::vector<std::pair<std::string, std::string>> Files;   // file, what its build threw ("" the writer failed)
        for (size_t K = 0; K < W.FailedFiles.size(); K++)
            Files.emplace_back(W.FailedFiles[K], K < W.FailedWhy.size() ? W.FailedWhy[K] : std::string());
        std::sort(Files.begin(), Files.end());
        for (const auto& [F, Why] : Files)
            T.Fail(Zone, DiskGame::Kind::Image, fs::path(F).stem().string(),
                   !Why.empty() ? Why : "not written: the image writer failed on it (" + fs::path(F).filename().string() + ")");
        if (const size_t Unnamed = W.Failed - (std::min)(W.Failed, Files.size()) + Missing)
            T.Fail(Zone, DiskGame::Kind::Image, "", std::to_string(Unnamed) + " not written: a link to an identical image's file not made, the image not read again");
    }

    // Decode's image; one that throws (the game's Oodle found nowhere: Siren::Decompress) is none,
    // what it threw in Why
    template <class F>
    std::unique_ptr<XImageDDS> ImageOrThrown(F Decode, std::string& Why)
    {
        Why.clear();
        try
        {
            return Decode();
        }
        catch (const std::exception& E)
        {
            Why = E.what();
            return nullptr;
        }
    }
}

void ZonekitZone::ExportNamedImages(const DiskGame::Context& C, DiskGame::Totals& T, const NamedImageDecoder& Decode, const char* Unread,
                                    bool ReferencesByName)
{
    NamedImages O;
    O.Decode = Decode;
    O.Unread = Unread;
    O.ReferencesByName = ReferencesByName;
    ExportNamedImages(C, T, O);
}

void ZonekitZone::ExportNamedImages(const DiskGame::Context& C, DiskGame::Totals& T, const NamedImages& O)
{
    using DiskGame::Kind;
    auto& Kt = T.Kinds[Kind::Image];
    std::vector<std::pair<std::string, int64_t>> Order;   // name, the image's position
    std::map<std::string, int64_t> ByName;
    std::set<std::string> ReferencedHere, DefinedHere, Lowered;
    for (const auto& I : R.Instances)
    {
        if (!OwnerIs(I, "image")) continue;
        std::string N = AssetName(Kind::Image, I.Pos + O.NameAt);
        const bool Reference = IsReference(Kind::Image, N, I.Pos);
        if (Reference) N = Referenced(Kind::Image, N);
        if (N.empty() || !C.Wants(Kind::Image, N)) continue;
        if (Reference)
        {
            if (O.ZoneOrder) Kt.References++;
            ReferencedHere.insert(N);
            continue;
        }
        DefinedHere.insert(N);
        if (!O.ZoneOrder) ByName.emplace(N, I.Pos);
        else if (Lowered.insert(ExportNaming::Lower(N)).second) Order.emplace_back(N, I.Pos);
    }
    for (const auto& N : ReferencedHere)
        if (!DefinedHere.count(N))
        {
            if (O.ReferencesByName)
            {
                ByName.emplace(N, -1);   // read by name below, else needed
                continue;
            }
            if (!O.ZoneOrder) Kt.References++;
            C.Needs(Kind::Image, N);
        }
    if (!O.ZoneOrder) Order.assign(ByName.begin(), ByName.end());
    const auto Decode = [&](size_t N, uint64_t& Key) {
        Key = 0;
        return O.KeyedDecode ? O.KeyedDecode(Order[N].first, Order[N].second, Key) : O.Decode(Order[N].first, Order[N].second);
    };
    ExportWriters::ImageSink Sink;
    const fs::path Dir = C.KindDir(Kind::Image);
    std::vector<uint64_t> Keys(Order.size());
    for (size_t N = 0; N < Order.size(); N++)
    {
        const auto& [ImageName, Pos] = Order[N];
        if (!C.Advance(N, Order.size(), ImageName)) break;
        std::string Threw;
        auto Dds = ImageOrThrown([&] { return Decode(N, Keys[N]); }, Threw);
        if (!Dds && Pos < 0 && Threw.empty())
        {
            Kt.References++;
            C.Needs(Kind::Image, ImageName);
            continue;
        }
        Kt.Seen++;
        if (Pos < 0) Counter("images_referenced_read_by_name")++;
        if (!Dds)
        {
            Counter("images_unread")++;
            T.Fail(Name(), Kind::Image, ImageName, !Threw.empty() ? Threw : std::string(O.Unread));
            continue;
        }
        const std::string Path = (Dir / (ExportNaming::SafeFileName(ImageName) + Sink.Extension())).string();
        if (Sink.LinkIfKnown(Keys[N], Path, N))
        {
            Kt.Known++;
            continue;
        }
        Sink.Write(std::move(Dds), Path);
    }
    size_t Missing = 0;
    const auto W = Sink.Finish([&](size_t Tag) { uint64_t Key = 0; std::string Threw; return ImageOrThrown([&] { return Decode(Tag, Key); }, Threw); },
                               Missing, [&](size_t Tag) { return Keys[Tag]; });
    Kt.Written += W.Written;
    Kt.Linked += W.Linked;
    FailUnwritten(T, Name(), W, Missing);
}

void ZonekitZone::ExportImageList(const DiskGame::Context& C, DiskGame::Totals& T, const ImageList& L)
{
    using DiskGame::Kind;
    auto& Kt = T.Kinds[Kind::Image];
    ExportWriters::ImageSink Sink;
    const fs::path Dir = C.KindDir(Kind::Image);
    std::set<std::string> ReferencedHere, DefinedHere;
    if (L.Prefetch)
    {
        // the images the loop below decodes, as it picks them
        std::vector<int64_t> Wanted;
        std::set<std::string> Names;
        for (const int64_t Pos : L.Order)
        {
            std::string ImageName = AssetName(Kind::Image, Pos + L.NameAt);
            const bool Reference = IsReference(Kind::Image, ImageName, Pos);
            if (Reference) ImageName = Referenced(Kind::Image, ImageName);
            if (Reference || ImageName.empty() || !C.Wants(Kind::Image, ImageName) || (L.Held && !L.Held(Pos))) continue;
            if (Names.insert(ImageName).second || !L.OnePerName) Wanted.push_back(Pos);
        }
        L.Prefetch(Wanted, [&C](size_t Done, size_t Of) { return C.Advance(Done, Of, "downloading full-size images"); });
    }
    for (size_t N = 0; N < L.Order.size(); N++)
    {
        const int64_t Pos = L.Order[N];
        std::string ImageName = AssetName(Kind::Image, Pos + L.NameAt);
        if (!C.Advance(N, L.Order.size(), ImageName)) break;
        const bool Reference = IsReference(Kind::Image, ImageName, Pos);
        if (Reference) ImageName = Referenced(Kind::Image, ImageName);
        if (L.NamesChecked && ImageName.empty()) continue;
        if (!C.Wants(Kind::Image, ImageName)) continue;
        // a name read through a misplaced back reference (the layout off in a zone)
        if (L.NamesChecked && std::any_of(ImageName.begin(), ImageName.end(), [](char Ch) { return Ch < 0x20 || Ch > 0x7e; }))
        {
            T.Fail(Name(), Kind::Image, "", "an image name that does not read");
            continue;
        }
        if (Reference || (L.Held && !L.Held(Pos)))
        {
            Kt.References++;
            ReferencedHere.insert(ImageName);
            continue;
        }
        if (!DefinedHere.insert(ImageName).second && L.OnePerName) continue;
        Kt.Seen++;
        const std::string Path = (Dir / (ExportNaming::SafeFileName(ImageName) + Sink.Extension())).string();
        if (Sink.LinkIfKnown(L.KeyOf(Pos, Sink.Extension()), Path, (size_t)Pos))
        {
            Kt.Known++;
            continue;
        }
        std::string Threw;
        auto Dds = ImageOrThrown([&] { return L.Decode(Pos, ImageName); }, Threw);
        if (!Dds)
        {
            if (!Threw.empty())
                T.Fail(Name(), Kind::Image, ImageName, Threw);
            else if (const std::string Why = L.Absent ? L.Absent(Pos) : std::string(); !Why.empty())
                T.Lacks(Name(), Kind::Image, ImageName, Why);
            else
                T.Fail(Name(), Kind::Image, ImageName, L.FailWhy ? L.FailWhy(Pos) : std::string());
            continue;
        }
        Sink.Write(std::move(Dds), Path);
    }
    size_t Missing = 0;
    const auto W = Sink.Finish([&](size_t Pos) { std::string Threw; return ImageOrThrown([&] { return L.Decode((int64_t)Pos, std::string()); }, Threw); },
                               Missing,
                               [&](size_t Pos) { return L.KeyOf((int64_t)Pos, Sink.Extension()); });
    Kt.Written += W.Written;
    Kt.Linked += W.Linked;
    FailUnwritten(T, Name(), W, Missing);
    // a reference to an image this zone also holds is no dependency
    for (const auto& N : ReferencedHere)
        if (!N.empty() && !DefinedHere.count(N)) C.Needs(Kind::Image, N);
}

void ZonekitZone::DefineImages(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
{
    for (const auto& I : R.Instances)
        if (OwnerIs(I, "image"))
        {
            const std::string N = AssetName(DiskGame::Kind::Image, I.Pos);
            if (!N.empty() && !IsReference(DiskGame::Kind::Image, N, I.Pos)) Out.push_back({ { DiskGame::Kind::Image, N }, I.Pos });
        }
}

bool ZonekitZone::LoadBytes(ZoneBytes& Out, std::string& Error)
{
    // (a zone held as a package's object from its package, PackedZones.h)
    return PackedZones::Read(Path, Out, Error);
}

std::vector<std::string> ZonekitZone::SourceFiles() const
{
    // a zone in a package: none (its resume index is kept for its bytes)
    if (PackedZones::Is(Path)) return {};
    return { FastFilePath() };
}

const ZoneTables::StreamRules& ZonekitZone::Rules() const
{
    return Loaded->Profile.Rules;
}

bool ZonekitZone::OwnerIs(const ZoneTables::ZoneResult::Instance& I, const char* Type) const
{
    return I.Owner < R.OwnerNames.size() && R.OwnerNames[I.Owner] == Type;
}

std::vector<int64_t> ZonekitZone::AllOf(const char* Type) const
{
    if (Partial)
    {
        const auto It = WholeRanked.find(Type);
        return It == WholeRanked.end() ? std::vector<int64_t>() : It->second;
    }
    std::vector<int64_t> Out;
    for (const auto& I : R.Instances)
        if (OwnerIs(I, Type)) Out.push_back(I.Pos);
    return Out;
}

std::string ZonekitZone::StringAt(uint64_t Address) const
{
    if (!Session || !Session->Contains(Address)) return std::string();
    std::string S;
    for (int64_t Off = (int64_t)(Address - Session->Origin()); Off >= 0 && Off < (int64_t)Bytes.size() && Bytes[(size_t)Off]; Off++)
        S.push_back((char)Bytes[(size_t)Off]);
    return S;
}

using wolff::ZoneTables::DecodeBackRef;

std::string ZonekitZone::TextAt(int64_t Field) const
{
    const uint64_t Value = PointerAt(Field);
    if (Session && Session->Contains(Value)) return StringAt(Value);
    int Block = 0;
    int64_t Off = 0, Pos = 0;
    if (Value == 0 || Value == Rules().Marker || !DecodeBackRef(Rules(), Value, Block, Off)) return std::string();
    if (!Memory) Memory = std::make_unique<ZoneTables::BlockMap>(R);
    if (!Memory->ZonePos(Block, Off, Pos)) return std::string();
    std::string S;
    for (; Pos < (int64_t)Bytes.size() && Bytes[(size_t)Pos]; Pos++) S.push_back((char)Bytes[(size_t)Pos]);
    return S;
}

ExportWriters::ModelTextures ZonekitZone::Textures(const DiskGame::Context& C) const
{
    // Model textures go to the run's images/ folder, each written once (skipprevimg), named from
    // the model's folder models/<name>/ (a copy per model would make most of an install-wide export's
    // files). With model_images, the model files name their own images/ folder, linked to these
    // once the run has written them (ModelImages.h).
    ExportWriters::ModelTextures T{ C.KindDir(DiskGame::Kind::Image), ModelImages::Relative(C),
                                    ExportWriters::ImageExtension(ExportWriters::ImageFormatSetting()) };
    T.PerMaterial = ModelImages::PerMaterial(C);
    return T;
}

// A zone's file as decompressed and its resume index (empty when that one was not read)
struct ZonekitZone::Read final : DiskGame::FileRead
{
    std::string Path, SourcesKey, ResumeFile;
    ZoneBytes Bytes;
    ZoneResume Index;
    uint64_t Footprint() const override
    {
        uint64_t N = Bytes.size() + Index.Names.size() * 24 + Index.Keys.size() * 16 + Index.ByHash.size() * 96;
        for (const auto& P : Index.Points) N += sizeof(P) + (P.Cursors.capacity() + P.Starts.capacity()) * 16;
        return N;
    }
};

std::unique_ptr<DiskGame::FileRead> ZonekitZone::TakeRead()
{
    if (SourcesKey.empty() || Bytes.empty()) return nullptr;
    Served(false);
    Session.reset();   // (served from a copy of the bytes: nothing reads them after this)
    auto Out = std::make_unique<Read>();
    Out->Path = Path, Out->SourcesKey = std::move(SourcesKey);
    Out->Bytes = std::move(Bytes);
    SourcesKey.clear();
    if (!Partial) return Out;
    Out->ResumeFile = ResumeFile;
    Out->Index = std::move(ResumeRead);
    Out->Index.Keys = std::move(Whole.Keys);
    Out->Index.ByHash = std::move(Whole.ByHash);
    Out->Index.Ranked = std::move(WholeRanked);
    return Out;
}

bool ZonekitZone::Open(std::string& Error)
{
    // (the steps' times, and what no step took: the locals let go on the way out)
    const auto Entered = std::chrono::steady_clock::now();
    const bool Opened = OpenSteps(Error);
    double Lapped = 0;
    for (const auto& S : Steps) Lapped += S.second;
    const double Rest = std::chrono::duration<double>(std::chrono::steady_clock::now() - Entered).count() - Lapped;
    if (Rest > 0) Steps.emplace_back("unlapped", Rest);
    return Opened;
}

bool ZonekitZone::OpenSteps(std::string& Error)
{
    auto Start = std::chrono::steady_clock::now();
    const auto Lap = [&](const char* Step) {
        const auto Now = std::chrono::steady_clock::now();
        Steps.emplace_back(Step, std::chrono::duration<double>(Now - Start).count());
        Start = Now;
        if (const auto& Clock = StageClock::Current()) Clock->Lap(std::string("open: ") + Step);
    };
    // what the run asks for, unless more than a partial open takes: the whole zone
    const DiskGame::Selection* Want = DiskGame::PartialScope::Wanted();
    if (Want != nullptr && OpenUnread(*Want, Error, Lap)) return true;
    if (Want != nullptr && Want->size() > Partially().Assets)
    {
        if (!OpensPartially() || Partially().Assets == 0) WholeWhy = "zones of this game are not opened for these kinds alone";
        Want = nullptr;
    }
    else if (Want != nullptr && !OpensPartially()) WholeWhy = "zones of this game are not opened for a few assets";
    // a run asking only for images the zone's resume index holds whole: served from it, the zone
    // not read (a model's textures in another zone)
    if (Want != nullptr && OpensPartially() && Heads().Size > 0)
        if (const std::vector<std::string> Sources = SourceFiles(); !Sources.empty())
            if ((Loaded = ExportWriters::ZoneProfile(ProfileName.empty() ? Profile() : ProfileName, Error)) != nullptr &&
                OpenFromHeads(*Want, ResumeIndex::FileFor(Path, ProfileKey(*Loaded), Sources), Lap))
                return true;
    {
        // (an install index reading a hard disk: one zone loaded at a time, DiskGame::IndexDiskLock)
        std::unique_lock<std::mutex> Disk;
        if (std::mutex* L = DiskGame::IndexDiskLock())
        {
            Disk = std::unique_lock<std::mutex>(*L);
            Lap("disk_wait");
        }
        // (the files, as they are before they are read; a zone in a package: read each time)
        const std::vector<std::string> Sources = SourceFiles();
        const std::string Key = Sources.empty() ? std::string() : FilesKey(Sources);
        const auto Given = DiskGame::PartialScope::Read();
        if (auto* Before = dynamic_cast<Read*>(Given.get()); Before != nullptr && !Key.empty() && Before->Path == Path && Before->SourcesKey == Key)
        {
            Bytes = std::move(Before->Bytes);
            ResumeFile = std::move(Before->ResumeFile);
            ResumeRead = std::move(Before->Index);
            Counters["zone_kept_read"]++;
        }
        else if (!LoadBytes(Bytes, Error)) return false;
        SourcesKey = Key;
    }
    Lap("load");
    Loaded = ExportWriters::ZoneProfile(ProfileName.empty() ? Profile() : ProfileName, Error);
    if (Loaded == nullptr) return false;
    Lap("profile");
    // a few assets asked: only them, from the zone's resume index, when it has one
    if (OpensPartially())
    {
        const std::vector<std::string> Sources = SourceFiles();
        if (ResumeFile.empty() && !Sources.empty()) ResumeFile = ResumeIndex::FileFor(Path, ProfileKey(*Loaded), Sources);
        if (ResumeFile.empty()) ResumeFile = ResumeIndex::FileFor(Path, ProfileKey(*Loaded), Bytes);
        Lap("resume_name");
        if (Want != nullptr)
        {
            if (OpenPartially(*Want, ResumeFile, Lap)) return true;
            Lap(WholeIsQuicker ? "whole_as_quick" : FellBack != nullptr ? FellBack : "partial_fell_back");
        }
        if (Want != nullptr && !WholeIsQuicker)
        {
            Counters[FellBack != nullptr ? FellBack : "partial_fell_back"]++;
            WholeWhy = ExportNaming::Lower(FellBack != nullptr ? FellBack : "partial_fell_back");
            for (const char* Head : { "partial_fell_back_", "partial_fell_back" })
                if (WholeWhy.starts_with(Head)) WholeWhy.erase(0, std::strlen(Head));
            std::replace(WholeWhy.begin(), WholeWhy.end(), '_', ' ');
            if (!WhyShort.empty()) WholeWhy += " (" + WhyShort + ")";
            if (!Unlisted.empty()) WholeWhy += std::string(": ") + DiskGame::KindName(Unlisted.front().K) + " " + Unlisted.front().Name;
        }
    }
    {
        ZoneTables::StreamRules Rs = Loaded->Profile.Rules;
        Rs.StartOffset = LayoutOffset();
        R = ZoneTables::WalkZone(Bytes, Loaded->Tables, Loaded->Profile.TypeNames, Rs, true);
    }
    if (R.ParseFailed)
    {
        Error = R.Why;
        return false;
    }
    Walked = R.Why == "walked to the end";
    Lap("walk");
    // the links resolved before the session (the walk's alone); from here on, the process-wide
    // session lock is held (the game's handlers and fixups reach process-wide state)
    ResolvedLinks L = ResolveLinks(R, Rules(), DerefAssetPointers(), Bytes);
    Lap("links");
    // whether its resume index is to be written again (an older format, without the heads its
    // game keeps now): files read before the session, its lock held by one zone at a time
    const bool Resumes = !ResumeFile.empty() && !R.Resume.empty();
    const bool ResumeStale = Resumes && (!ResumeIndex::IsCurrent(ResumeFile) || !HeadsKept(ResumeFile));
    if (Resumes) Lap("resume_check");
    auto Taken = VirtualGameSession::Acquire();
    Lap("session_wait");
    const VirtualGameSession::Handlers H = Handlers();
    Session = std::make_unique<VirtualGameSession>(std::move(Taken), LiveGame(), ZoneMemory::Copy(Bytes), H, Rules().PointerSize);
    Lap("session");
    BeginServing();
    Relocate(L);
    Lap("relocate");
    Fixups();
    Lap("fixups");
    // the resume index a later partial open reads (one of an older format written again, one
    // without the heads its game keeps now, or one that did not list an asset the zone defines)
    if (Resumes && (ResumeStale || NoCamoItems || NoSoundHolders || DefinesAny(Unlisted)))
    {
        WriteResume(ResumeFile);
        Lap("resume_index");
        // a few assets asked, the index now listing them: the run opens the zone again, partially
        // (DiskGame::OpenZone), not every asset's zones beside and materials elsewhere read for them
        BetterAgain = Want != nullptr && DefinesAll(*Want);
    }
    return true;
}

bool ZonekitZone::OpenPartially(const DiskGame::Selection& Want, const std::string& File, const std::function<void(const char*)>& Lap)
{
    // why it is read whole, named in the open's steps (partial_fell_back_<why>)
    const auto ReadWhole = [&](const char* Why) {
        FellBack = Why;
        return false;
    };
    // (read already, by the open before this one)
    ZoneResume Z = std::move(ResumeRead);
    ResumeRead = {};
    std::error_code Ec;
    if (Z.Points.empty() && !ResumeIndex::Load(File, Z)) return ReadWhole(fs::exists(File, Ec) ? "partial_fell_back_index_unread" : "partial_fell_back_no_index");
    Lap("resume_read");
    // an index without a type the game counts is from before it did: read whole; so is one
    // without the heads the game keeps (Heads)
    for (const std::string& T : Ranked())
        if (!Z.Ranked.count(T)) return ReadWhole("partial_fell_back_type_not_ranked");
    if (!HeadsKept(File)) return ReadWhole("partial_fell_back_no_heads");
    // an asset the index does not list (one written before the names it has now) is read whole
    std::vector<size_t> Targets;
    const std::vector<std::string> Types = ResumeTypes();
    // a sound in an alias list or a bank: every asset of their types
    if (!SoundTypes().empty() && std::any_of(Want.begin(), Want.end(), [](const auto& A) { return A.K == DiskGame::Kind::Sound; }))
    {
        std::set<size_t> Holders;
        for (size_t N = 0;; N++)
        {
            const size_t P = Z.Find(Types, Types[(size_t)DiskGame::Kind::Sound], SoundHolderKey(N));
            if (P == SIZE_MAX) break;
            Holders.insert(P);
        }
        Targets.assign(Holders.begin(), Holders.end());
        NoSoundHolders = Targets.empty();
        // an asset walked alone costs some five times its share of the whole walk: a zone made of its alias lists (Modern
        // Warfare 2's, 4 700 of them) is walked whole sooner, and kept as such
        if (Targets.size() * 5 > Z.Points.size())
        {
            WholeIsQuicker = true;
            return false;
        }
    }
    const bool Holders = !Targets.empty();
    const size_t HolderWalks = Targets.size();
    for (const auto& A : Want)
        if (Holders && A.K == DiskGame::Kind::Sound) continue;
        else if (const size_t P = Z.Find(Types, Types[(size_t)A.K], A.Name); P != SIZE_MAX) Targets.push_back(P);
        else Unlisted.push_back(A);
    const PartialLimits Limits = Partially();
    if (!Unlisted.empty())
    {
        Counters["partial_not_indexed"] += Unlisted.size();
        return ReadWhole("partial_fell_back_asset_unlisted");
    }
    // a camo's item walked with it, which names it (CamoLayout::ItemAt); an index without them is written again
    std::set<size_t> Items;
    if (CamoItemAt && std::any_of(Want.begin(), Want.end(), [](const auto& A) { return A.K == DiskGame::Kind::Camo; }))
    {
        const std::string& Bundles = Types[(size_t)DiskGame::Kind::ScriptBundles];
        NoCamoItems = Z.Find(Types, Bundles, CamoItemKey("")) == SIZE_MAX;
        if (NoCamoItems) return ReadWhole("partial_fell_back_no_camo_items");
        for (const auto& A : Want)
            if (A.K == DiskGame::Kind::Camo)
                if (const size_t P = Z.Find(Types, Bundles, CamoItemKey(A.Name)); P != SIZE_MAX) Items.insert(P);
    }
    if (Targets.empty() || Targets.size() > Limits.Walks + HolderWalks) return ReadWhole("partial_fell_back_too_many");
    ZoneTables::StreamRules Rs = Loaded->Profile.Rules;
    Rs.StartOffset = LayoutOffset();
    ResolveHints H;
    H.Points = &Z.Points;
    H.Keys = &Z.Keys;
    H.ByHash = &Z.ByHash;
    // the asked assets, then every asset their links reach (a cap: a composite reaching most of
    // the zone is read whole)
    const size_t AtMost = Limits.Walks + 2 * HolderWalks;   // (each alias list reaches its loaded sounds)
    bool Ok = true;
    std::string Short;   // why it is not
    Lap("walk: found");
    ZoneTables::ZoneResult M;
    ZoneTables::WalkOnLargeStack([&, Clock = StageClock::Current()] {
        const StageClock::On Timed(Clock);   // (another thread, waited for)
        ZoneTables::PartialWalk PW(Bytes, Loaded->Tables, Loaded->Profile.TypeNames, Rs, std::move(Z.Points));
        H.Points = &PW.ResumePoints();   // (tens of thousands: given to the walk, and back with its result, not copied)
        Ok = PW.Ok();
        if (!Ok) return;
        Lap("walk: points");
        PW.UseKeys(H.Keyed());
        PW.AddAssetHashes(Z.ByHash);
        Lap("walk: keys");
        std::set<size_t> Seen;
        // an item, and what it points at, no further (its links reach most of the zone's bundles: 3 600 assets for one
        // of Modern Warfare 4's)
        if (!Items.empty())
        {
            for (const size_t P : Items) Ok = Ok && PW.Walk(P) != nullptr;
            if (!Ok) return;
            for (const size_t P : MissingOwners(PW.Merged(&Items), Rs, PW, H)) Ok = Ok && PW.Walk(P) != nullptr;
            if (!Ok) return;
            // (an owner a walk took on demand included)
            for (const auto& [P, Result] : PW.Walked()) Seen.insert(P);
            for (const size_t P : Targets) Seen.erase(P);
        }
        Ok = WalkReached(PW, Targets, Rs, H, Seen, Counters["partial_rounds"], AtMost);
        Lap("walk");
        if (!Ok) Short = std::to_string(PW.Walked().size()) + " assets walked, " + (PW.Walked().size() > AtMost ? "over the limit" : PW.Why());
        if (Ok)
        {
            M = PW.Merged();
            Lap("walk: merged");
            Listed = PW.ListedTypes();
            Lap("walk: types");
        }
    });
    if (!Ok)
    {
        WhyShort = Short;
        return ReadWhole("partial_fell_back_walk_short");
    }
    Z.Points = std::move(M.Resume);
    M.Resume.clear();
    H.Points = &Z.Points;
    R = std::move(M);
    Walked = true;
    Partial = true;
    SoundsWalked = Holders;
    Counters["partial_assets_walked"] += R.Instances.empty() ? 0 : (size_t)std::count_if(R.Instances.begin(), R.Instances.end(), [](const auto& I) { return I.Parent < 0; });
    Lap("walk: let go");
    ResolvedLinks L = ResolveLinks(R, Rs, DerefAssetPointers(), Bytes, &H);
    Whole.Keys = std::move(Z.Keys);
    Whole.ByHash = std::move(Z.ByHash);
    WholeRanked = std::move(Z.Ranked);
    ResumeRead = std::move(Z);
    auto Taken = VirtualGameSession::Acquire();
    Lap("links");
    const VirtualGameSession::Handlers Hd = Handlers();
    const ICoDGame& Game = LiveGame();
    Lap("live_game");
    ZoneMemory::Copy Served(Bytes);
    Lap("copy");
    Session = std::make_unique<VirtualGameSession>(std::move(Taken), Game, std::move(Served), Hd, Rules().PointerSize);
    Lap("session");
    BeginServing();
    Relocate(L);
    Lap("relocate");
    Fixups();
    Lap("fixups");
    return true;
}

bool ZonekitZone::DefinesAny(const std::vector<DiskGame::AssetId>& Assets) const
{
    if (Assets.empty()) return false;
    std::vector<std::pair<DiskGame::AssetId, int64_t>> Named;
    Resumed(Named);
    std::set<std::pair<DiskGame::Kind, std::string>> Here;
    for (const auto& [A, Pos] : Named) Here.emplace(A.K, ExportNaming::Lower(A.Name));
    return std::any_of(Assets.begin(), Assets.end(), [&](const DiskGame::AssetId& A) { return Here.count({ A.K, ExportNaming::Lower(A.Name) }) > 0; });
}

bool ZonekitZone::DefinesAll(const DiskGame::Selection& Assets) const
{
    if (Assets.empty()) return false;
    std::vector<std::pair<DiskGame::AssetId, int64_t>> Named;
    Resumed(Named);
    std::set<std::pair<DiskGame::Kind, std::string>> Here;
    for (const auto& [A, Pos] : Named) Here.emplace(A.K, ExportNaming::Lower(A.Name));
    return std::all_of(Assets.begin(), Assets.end(), [&](const DiskGame::AssetId& A) { return Here.count({ A.K, ExportNaming::Lower(A.Name) }) > 0; });
}

bool ZonekitZone::HeadsKept(const std::string& ResumeFile) const
{
    ResumeIndex::Heads Kept;
    return Heads().Size == 0 || Kept.Open(ResumeIndex::HeadsFile(ResumeFile));
}

std::vector<std::string> ZonekitZone::ResumeTypes() const
{
    using DiskGame::Kind;
    std::vector<std::string> Types;
    for (const Kind K : DiskGame::AllKinds())
    {
        const char* Own = K == Kind::Model ? ModelType() : K == Kind::Anim ? AnimType() : K == Kind::Image ? ImageType() : K == Kind::Material ? MaterialType : nullptr;
        std::string Name = Own != nullptr && *Own ? Own : DiskGame::KindName(K);
        // (one name per id: a type another kind took first keeps the kind's name)
        if (std::find(Types.begin(), Types.end(), Name) != Types.end()) Name = std::string("#") + DiskGame::KindName(K);
        Types.push_back(std::move(Name));
    }
    return Types;
}

void ZonekitZone::ResumeSounds(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
{
    const std::vector<const char*> Types = SoundTypes();
    if (Types.empty())
    {
        // a file several sounds are written to is left out (the zone read whole for it, as its export)
        std::vector<std::pair<DiskGame::AssetId, int64_t>> Found;
        SoundsAt(Found);
        std::unordered_map<std::string, int> Times;
        for (const auto& [A, Pos] : Found) Times[ExportNaming::Lower(A.Name)]++;
        for (auto& [A, Pos] : Found)
            if (Times[ExportNaming::Lower(A.Name)] == 1) Out.push_back({ std::move(A), Pos });
        return;
    }
    size_t N = 0;
    for (const auto& I : R.Instances)
        if (std::any_of(Types.begin(), Types.end(), [&](const char* T) { return OwnerIs(I, T); }))
            Out.push_back({ { DiskGame::Kind::Sound, SoundHolderKey(N++) }, I.Pos });
}

std::vector<DiskGame::AssetId> ZonekitZone::NotAlone(const std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Listed) const
{
    std::vector<std::pair<DiskGame::AssetId, int64_t>> Found;
    Resumed(Found);
    std::set<std::pair<DiskGame::Kind, std::string>> At;
    for (const auto& [A, Pos] : Found)
        if (Pos >= 0) At.emplace(A.K, ExportNaming::Lower(A.Name));
    std::vector<DiskGame::AssetId> Out;
    for (const auto& [A, W] : Listed)
        if (!BesideZone(A.K) && (A.K != DiskGame::Kind::Sound || SoundTypes().empty()) && !At.contains({ A.K, ExportNaming::Lower(A.Name) })) Out.push_back(A);
    return Out;
}

void ZonekitZone::SoundsAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
{
    std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>> Listed;
    std::vector<int64_t> At;
    if (!SoundHeaders(Listed, &At) || At.size() != Listed.size()) return;
    for (size_t N = 0; N < Listed.size(); N++) Out.push_back({ std::move(Listed[N].first), At[N] });
}

void ZonekitZone::WriteResume(const std::string& File) const
{
    // each asset a run may ask for -> the resume point whose walk holds it (the index's)
    const std::vector<std::string> Types = ResumeTypes();
    std::vector<std::pair<DiskGame::AssetId, int64_t>> Named;
    Resumed(Named);
    std::vector<ResumeIndex::Named> Assets;
    Assets.reserve(Named.size());
    bool Camos = false;
    for (const auto& [A, Pos] : Named)
    {
        Assets.push_back({ Types[(size_t)A.K], A.Name, Pos });
        if (A.K != DiskGame::Kind::Camo || !CamoItemAt) continue;
        const std::string& Bundles = Types[(size_t)DiskGame::Kind::ScriptBundles];
        if (!std::exchange(Camos, true)) Assets.push_back({ Bundles, CamoItemKey(""), Pos });
        if (const int64_t Item = CamoItemAt(Pos); Item >= 0) Assets.push_back({ Bundles, CamoItemKey(A.Name), Item });
    }
    // nothing a run may ask of this zone: a partial open would never find its asset there (two in three
    // of the small files kept were these). A zone beside writes its own (IwBeside::Set::Load)
    if (Assets.empty()) return;
    ResumeIndex::Save(File, ResumeIndex::FromWalk(R, Bytes, Rules(), Assets, Types, Ranked()));
    // the images an export reads in their record alone (and the data it points at), as served;
    // as loaded with their own reads after them (Spec.Reads)
    if (const HeadSpec Spec = Heads(); Spec.Size > 0)
    {
        std::map<int64_t, std::string> Records;
        const ByteView Img = Spec.Reads ? Zone() : Image();
        for (const auto& I : R.Instances)
        {
            if (!OwnerIs(I, Spec.Type) || I.Pos < 0 || I.Pos + Spec.Size > (int64_t)Img.size()) continue;
            const ByteView Head = Img.subspan((size_t)I.Pos, (size_t)Spec.Size);
            std::string Record(reinterpret_cast<const char*>(Head.data()), Head.size());
            bool Whole = true;
            for (const auto& D : Spec.Data)
            {
                const uint64_t Raw = At<uint64_t>(Img, I.Pos + D.At);
                const int64_t From = Off(PointerAt(I.Pos + D.At));
                const uint64_t N = D.Bytes(Head);
                uint32_t Length = ~0u;
                if (From >= 0 && N <= D.Max && From + (int64_t)N <= (int64_t)Img.size())
                    Length = (uint32_t)N;
                else if (Raw != 0)
                    Whole = false;
                Record.append(reinterpret_cast<const char*>(&Length), 4);
                if (Length != ~0u) Record.append(reinterpret_cast<const char*>(Img.data()) + From, Length);
            }
            // each later read of its type within it (its children's are theirs): their count, then
            // each one's size and bytes
            if (Spec.Reads && Whole)
            {
                std::vector<uint32_t> Own;
                uint64_t Total = 0;
                for (uint32_t K = I.FirstRead + 1; Whole && K < I.EndRead; K++)
                    if (R.Owners[K] == I.Owner)
                    {
                        const int64_t N = R.Reads[K], From = R.ReadPos[K];
                        Total += N < 0 ? 0 : (uint64_t)N;
                        Whole = N >= 0 && From >= 0 && From + N <= (int64_t)Img.size() && Total <= Spec.ReadsMax;
                        Own.push_back(K);
                    }
                const uint32_t Count = (uint32_t)Own.size();
                Record.append(reinterpret_cast<const char*>(&Count), 4);
                for (const uint32_t K : Own)
                    if (Whole)
                    {
                        Record.append(reinterpret_cast<const char*>(&R.Reads[K]), 8);
                        Record.append(reinterpret_cast<const char*>(Img.data()) + R.ReadPos[K], (size_t)R.Reads[K]);
                    }
            }
            if (Whole) Records.emplace(I.Pos, std::move(Record));
        }
        // (Spec.Reads) a name of several images is kept when they all are, the same bytes: the
        // whole zone's export writes each one
        std::map<uint64_t, std::pair<std::string, std::string>> Kept;
        std::set<uint64_t> Unsure;
        for (const auto& [A, Pos] : Named)
        {
            if (A.K != DiskGame::Kind::Image) continue;
            const uint64_t Hash = ResumeIndex::NameHash(A.K, A.Name);
            const auto It = Records.find(Pos);
            if (It == Records.end())
            {
                if (Spec.Reads) Unsure.insert(Hash);
                continue;
            }
            const auto [Had, New] = Kept.try_emplace(Hash, A.Name, It->second);
            if (Spec.Reads && !New && Had->second.second != It->second) Unsure.insert(Hash);
        }
        for (const uint64_t Hash : Unsure) Kept.erase(Hash);
        ResumeIndex::SaveHeads(ResumeIndex::HeadsFile(File), Kept);
    }
}

ZonekitZone::HeadSpec ZonekitZone::ModernIwHeads()
{
    HeadSpec S;
    S.Type = "image";
    S.Size = 0x40;
    S.Data = { { 0x38, [](ByteView R) { return (uint64_t)ExportNaming::At<uint32_t>(R, 0x18); }, 256 << 10 },
               { 0x30, [](ByteView R) { return (uint64_t)ExportNaming::At<uint8_t>(R, 0x2e) * 24; } } };
    return S;
}

void ZonekitZone::WriteSoundFile(const DiskGame::Context& C, DiskGame::Totals& T, const std::string& File, const uint8_t* Data, size_t Size,
                                 const char* Written, ExportWriters::SoundSink* Sink)
{
    const std::string Format = Sink ? Sink->Format() : ExportWriters::SoundFormatSetting(), Out = ExportWriters::SoundFileName(File, Format);
    const fs::path Path = (C.KindDir(DiskGame::Kind::Sound) / fs::path(std::u8string(Out.begin(), Out.end()))).make_preferred();
    if (Sink != nullptr)
    {
        WriteSoundTo(T, *Sink, ExportWriters::SoundSource::OfFile(Data, Size, File), Path, File, Written);
        return;
    }
    std::string Why;
    if (ExportWriters::WriteSound(ExportWriters::SoundSource::OfFile(Data, Size, File), Path, Format, &Why))
    {
        T.Kinds[DiskGame::Kind::Sound].Written++;
        Counter(Written)++;
    }
    else
        T.Fail(Name(), DiskGame::Kind::Sound, File, Why);
}

void ZonekitZone::FinishSoundFiles(ExportWriters::SoundSink& Sink)
{
    Sink.Finish();
    for (const auto& [Key, N] : SoundFileCounts) Counter(Key) += N;
    SoundFileCounts.clear();
}

void ZonekitZone::WriteSoundTo(DiskGame::Totals& T, ExportWriters::SoundSink& Sink, const ExportWriters::SoundSource& S, const fs::path& Path,
                               const std::string& Asset, const char* Written, std::shared_ptr<const void> Keep)
{
    Sink.Write(S, Path,
               [this, &T, &Kt = T.Kinds[DiskGame::Kind::Sound], Asset, Counted = std::string(Written ? Written : "")](
                   bool Ok, const std::string& Why, const std::string& Crash) {
                   if (Ok)
                   {
                       Kt.Written++;
                       if (!Counted.empty()) SoundFileCounts[Counted]++;
                   }
                   else
                       T.Fail(Name(), DiskGame::Kind::Sound, Asset, Crash.empty() ? Why : Crash);
               },
               std::move(Keep));
}

ExportWriters::SoundSink::ExportDone ZonekitZone::SoundExported(DiskGame::Totals& T, const std::string& Asset)
{
    return [this, &T, &Kt = T.Kinds[DiskGame::Kind::Sound], Asset](int Code, const std::string& Crash) {
        if (Code == static_cast<int>(ExportGameResult::Success)) Kt.Written++;
        else T.Fail(Name(), DiskGame::Kind::Sound, Asset, "code " + std::to_string(Code) + " " + Crash);
    };
}

bool ZonekitZone::TellSoundHead(const DiskGame::Context& C, DiskGame::Totals& T, const ExportWriters::SoundSource& S, const fs::path& Path, size_t Have)
{
    // (its name as the dry run's sink names what it is handed: the file under the sound folder, no extension)
    const fs::path Dir = fs::path(C.OutRoot) / DiskGame::KindFolder(DiskGame::Kind::Sound);
    DiskGame::SoundHeader H;
    if (!C.OnSoundHeader || !DiskGame::Sizes::HeaderOfHead(S, Path.lexically_relative(Dir).replace_extension().string(), Have, H))
    {
        if (C.OnSoundHeader) Counter("sounds_header_read_whole")++;
        return false;
    }
    T.Counters["sound_headers"] = 1;
    Counter("sounds_header_told")++;
    C.OnSoundHeader(H);
    return true;
}

bool ZonekitZone::TellWavNeedsHeader(const DiskGame::Context& C, DiskGame::Totals& T, const CoDSound_t& Sound, const fs::path& Path)
{
    const uint64_t Data = Sound.AssetPointer, Size = Sound.AssetSize;
    const int64_t At = Off(Data);
    const size_t Header = ::Sound::GetMaximumWAVHeaderSize(), Samples = (size_t)std::min<uint64_t>(Size, 32);
    if (!C.OnSoundHeader || Sound.DataType != SoundDataTypes::WAV_NeedsHeader || Sound.IsFileEntry || Size == 0 ||
        !Live().Contains(Data + Size - 1) || At < 0 || (uint64_t)At + Samples > Image().size())
        return false;
    std::vector<uint8_t> Head(Header + Samples);
    ::Sound::WriteWAVHeaderToStream(reinterpret_cast<int8_t*>(Head.data()), (uint32_t)Sound.FrameRate, (uint32_t)Sound.ChannelsCount, (uint32_t)Size);
    std::memcpy(Head.data() + Header, Image().data() + At, Samples);
    ExportWriters::SoundSource S;
    S.Data = Head.data();
    S.Size = S.Available = (uint32_t)(Header + Size);   // (XSound::DataSize)
    S.Extension = ".wav";
    return TellSoundHead(C, T, S, Path, Head.size());
}

DiskGame::Weight ZonekitZone::ModernIwImageWeight(int64_t Pos, uint32_t (*Dxgi)(uint8_t Format)) const
{
    constexpr int64_t Loaded = 0x18, Width = 0x20, Height = 0x22, Format = 0x2a, MipCount = 0x2e, Mips = 0x30, Pixels = 0x38, MipSize = 24, Packed = 16;
    const ByteView Img = Image();
    if (Pos < 0 || Pos + 0x40 > (int64_t)Img.size()) return {};
    const uint32_t W = At<uint16_t>(Img, Pos + Width), H = At<uint16_t>(Img, Pos + Height);
    if (At<uint64_t>(Img, Pos + Pixels) != 0) return DiskGame::Sizes::ImageWeight(At<uint32_t>(Img, Pos + Loaded), W, H);
    const int64_t Table = Off(PointerAt(Pos + Mips));
    const uint32_t Count = At<uint8_t>(Img, Pos + MipCount) & 0xf;
    if (Table < 0 || Count == 0 || Table + Count * MipSize > (int64_t)Img.size()) return {};
    const auto Running = [&](uint32_t K) { return (At<uint64_t>(Img, Table + K * MipSize + Packed) >> 30) & 0x1FFFFFFF; };
    for (uint32_t K = Count; K-- > 0;)
    {
        const uint64_t Key = At<uint64_t>(Img, Table + K * MipSize);
        if (CoDAssets::GamePackageCache == nullptr || !CoDAssets::GamePackageCache->Exists(Key)) continue;
        const uint32_t Shift = Count - 1 - K, LevelW = std::max(1u, W >> Shift), LevelH = std::max(1u, H >> Shift);
        if (Dxgi != nullptr) return DiskGame::Sizes::ImageWeight(LevelW, LevelH, Dxgi(At<uint8_t>(Img, Pos + Format)), 1, 1);
        return DiskGame::Sizes::ImageWeight(Running(K) - (K ? Running(K - 1) : 0), LevelW, LevelH);
    }
    return {};
}

bool ZonekitZone::OpenUnread(const DiskGame::Selection& Want, std::string& Error, const std::function<void(const char*)>& Lap)
{
    if (Want.empty() || !std::all_of(Want.begin(), Want.end(), [this](const DiskGame::AssetId& A) { return BesideZone(A.K); })) return false;
    // (a zone that is not there is still told as such)
    if (std::error_code Ec; !fs::is_regular_file(FastFilePath(), Ec)) return false;
    Loaded = ExportWriters::ZoneProfile(ProfileName.empty() ? Profile() : ProfileName, Error);
    if (Loaded == nullptr) return false;
    Lap("profile");
    // (the zone's head alone, empty: a reader may read it there)
    Bytes.clear();
    Bytes.resize(0x20);
    R = ZoneTables::ZoneResult();
    Walked = true;
    Partial = true;
    Counters["zone_unread"]++;
    auto Taken = VirtualGameSession::Acquire();
    Lap("session_wait");
    const VirtualGameSession::Handlers Hd = Handlers();
    Session = std::make_unique<VirtualGameSession>(std::move(Taken), LiveGame(), ZoneMemory::Copy(Bytes), Hd, Rules().PointerSize);
    BeginServing();
    Fixups();
    Lap("session");
    return true;
}

bool ZonekitZone::OpenFromHeads(const DiskGame::Selection& Want, const std::string& File, const std::function<void(const char*)>& Lap)
{
    const HeadSpec Spec = Heads();
    if (File.empty() || Want.empty() || !ResumeIndex::IsCurrent(File) ||
        std::any_of(Want.begin(), Want.end(), [](const DiskGame::AssetId& A) { return A.K != DiskGame::Kind::Image; }))
        return false;
    ResumeIndex::Heads Kept;
    if (!Kept.Open(ResumeIndex::HeadsFile(File))) return false;
    std::vector<std::pair<std::string_view, std::string_view>> Use;
    for (const auto& A : Want)
    {
        std::string_view Name, Record;
        if (!Kept.Find(ResumeIndex::NameHash(A.K, A.Name), Name, Record) || (int64_t)Record.size() < Spec.Size) return false;
        Use.emplace_back(Name, Record);
    }
    Lap("resume_read");
    // the records one after the other (16-aligned), each one's pixels (when kept) and name after it,
    // its pointers linked to them: the zone a walk of those images alone would have given
    Bytes.clear();
    R = ZoneTables::ZoneResult();
    R.OwnerNames = { Spec.Type };
    ResolvedLinks L;
    // a read of the walk of those images alone, owned by their type
    const auto Read = [this](int64_t Size, int64_t Pos) {
        R.Reads.push_back(Size);
        R.Owners.push_back(0);
        R.ReadPos.push_back(Pos);
        R.ReadMem.push_back(-1);
    };
    // (Spec.Reads) the zone's head left empty: a reader may read it there (Black Ops 4's string table)
    if (Spec.Reads) Bytes.resize(0x20);
    for (const auto& [Name, Record] : Use)
    {
        const int64_t Pos = ((int64_t)Bytes.size() + 15) & ~(int64_t)15;
        Bytes.resize((size_t)Pos);
        Bytes.insert(Bytes.end(), Record.begin(), Record.begin() + Spec.Size);
        ZoneTables::ZoneResult::Instance I;
        I.FirstRead = (uint32_t)R.Reads.size();
        if (Spec.Reads) Read(Spec.Size, Pos);
        size_t At = (size_t)Spec.Size;
        for (const auto& D : Spec.Data)
        {
            uint32_t Length = ~0u;
            if (At + 4 > Record.size()) return false;
            std::memcpy(&Length, Record.data() + At, 4);
            At += 4;
            if (Length == ~0u) continue;
            if (At + Length > Record.size()) return false;
            const int64_t Data = ((int64_t)Bytes.size() + 15) & ~(int64_t)15;
            Bytes.resize((size_t)Data);
            Bytes.insert(Bytes.end(), Record.begin() + At, Record.begin() + At + Length);
            At += Length;
            L.Links.emplace_back(Pos + D.At, Data);
        }
        if (Spec.Reads)
        {
            uint32_t Count = 0;
            if (At + 4 > Record.size()) return false;
            std::memcpy(&Count, Record.data() + At, 4);
            At += 4;
            for (uint32_t K = 0; K < Count; K++)
            {
                int64_t Size = 0;
                if (At + 8 > Record.size()) return false;
                std::memcpy(&Size, Record.data() + At, 8);
                At += 8;
                if (Size < 0 || At + (uint64_t)Size > Record.size()) return false;
                const int64_t Data = ((int64_t)Bytes.size() + 15) & ~(int64_t)15;
                Bytes.resize((size_t)Data);
                Bytes.insert(Bytes.end(), Record.begin() + At, Record.begin() + At + Size);
                At += (size_t)Size;
                Read(Size, Data);
            }
        }
        if (Spec.NameAt >= 0)
        {
            L.Links.emplace_back(Pos + Spec.NameAt, (int64_t)Bytes.size());
            Bytes.insert(Bytes.end(), Name.begin(), Name.end());
            Bytes.push_back(0);
        }
        I.EndRead = (uint32_t)R.Reads.size();
        I.Pos = Pos;
        I.End = Pos + Spec.Size;
        R.Instances.push_back(I);
    }
    Walked = true;
    Partial = true;
    Counters["partial_from_heads"] += Use.size();
    Lap("walk");
    auto Taken = VirtualGameSession::Acquire();
    const VirtualGameSession::Handlers Hd = Handlers();
    const ICoDGame& Game = LiveGame();
    Lap("live_game");
    Session = std::make_unique<VirtualGameSession>(std::move(Taken), Game, ZoneMemory::Copy(Bytes), Hd, Rules().PointerSize);
    BeginServing();
    Relocate(L);
    Fixups();
    Lap("fixups");
    return true;
}

void ZonekitZone::Relocate(const ResolvedLinks& L)
{
    for (const auto& [Field, Target] : L.Links) Session->Link((uint64_t)Field, (uint64_t)Target);
    for (const auto& [Name, N] : L.Counters) Counters[Name] += N;
}

bool ZonekitZone::Park()
{
    if (!Session) return false;
    Served(false);
    ServedPackages.reset();
    ServingThis.reset();
    ParkedImage = Session->Release();
    Session.reset();
    return true;
}

void ZonekitZone::Resume()
{
    if (Session) return;
    Session = std::make_unique<VirtualGameSession>(VirtualGameSession::Acquire(), LiveGame(), std::move(ParkedImage), Handlers(), Rules().PointerSize);
    BeginServing();
    Served(true);
}

void ZonekitZone::Measures(DiskGame::Totals& T) const
{
    for (const auto& [Name, N] : Counters) T.Counters[Name] += N;
}

void ZonekitZone::ExportLive(DiskGame::Kind K, const char* Type, const DiskGame::Context& C, DiskGame::Totals& T)
{
    auto& Kt = T.Kinds[K];
    // the kind's assets first, for the progress count
    std::vector<std::pair<int64_t, std::string>> Assets;
    std::set<std::string> ReferencedHere, DefinedHere;
    for (const auto& I : R.Instances)
    {
        if (!OwnerIs(I, Type)) continue;
        std::string Name = AssetName(K, I.Pos);
        if (const char* Why = Unwritable(K, I.Pos))
        {
            if (C.Wants(K, Name)) Counter(Why)++;
            continue;
        }
        const bool Reference = IsReference(K, Name, I.Pos);
        if (Reference) Name = Referenced(K, Name);
        if (!C.Wants(K, Name)) continue;
        if (Reference)
        {
            Kt.References++;
            ReferencedHere.insert(Name);
            continue;
        }
        DefinedHere.insert(Name);
        Assets.emplace_back(I.Pos, std::move(Name));
    }
    // what only a reference names here is needed from the zone that defines it
    for (const auto& N : ReferencedHere)
        if (!N.empty() && !DefinedHere.count(N)) C.Needs(K, N);
    // A model's textures are named where the image kind writes them (images/<name>) and written
    // by it once the models are done. A slot without an image, or whose pointer lands on no
    // image the walk read (inside its material: a link the layout gets wrong), is left out.
    std::set<std::string> TextureNames;
    std::unordered_set<int64_t> Images;
    size_t NotImage = 0;
    ExportWriters::ModelTextures Tex = Textures(C);
    const bool ListCamos = K == DiskGame::Kind::Model && C.Camo == "list";
    if (K == DiskGame::Kind::Model && C.Camo == "none") Tex.Camo = Undressed();
    else if (K == DiskGame::Kind::Model && !C.Camo.empty() && !ListCamos)
        if (Tex.Camo = CamoNamed(C.Camo); !Tex.Camo) T.Warnings.push_back(ZoneName + ": no camo " + C.Camo + " here, its models written without it");
    if (K == DiskGame::Kind::Model && ExporterOf(DiskGame::Kind::Image) != nullptr)
    {
        // first: another zone may be opened meanwhile, this one parked
        Tex.Fill = HeaderFiller(C);
        for (const auto& I : R.Instances)
            if (OwnerIs(I, ImageType())) Images.insert(I.Pos);
        Tex.Take = [&](XImage_t& I) {
            if (I.ImagePtr == 0 || I.ImageName.empty()) return false;
            if (I.ImagePtr != ExportWriters::ImageElsewhere && !Images.count((int64_t)(I.ImagePtr - Session->Origin())))
            {
                // an image of a zone served beside is taken, but an engine built-in there ($white,
                // $identitynormalmap) is left out, as when no zone held it
                const bool Beside = ImageBeside(I.ImagePtr);
                if (!Beside) NotImage++;
                if (!Beside || I.ImageName[0] == '$') return false;
            }
            I.ImageName = Referenced(DiskGame::Kind::Image, I.ImageName);   // ",name" is name
            TextureNames.insert(I.ImageName);
            I.ImageName = ExportNaming::SafeFileName(I.ImageName);
            return true;
        };
    }
    // the models' files written by a pool while the next model is read; a model whose files then
    // fail is counted as ExportModel's failures are
    std::optional<ExportWriters::ModelFilesOnPool> Files;
    if (K == DiskGame::Kind::Model)
    {
        Files.emplace();
        ExportWriters::TakeEmptyModels();   // an earlier run's, cancelled
    }
    // where the reading thread's time goes (time_model_*_ms)
    auto& Times = ExportWriters::Times();
    const uint64_t ReadUs = Times.ModelReadUs, TexturesUs = Times.ModelTexturesUs, TranslateUs = Times.ModelTranslateUs;
    const auto Ms = [](auto Since) { return (size_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - Since).count(); };
    const auto Spent = [&]() {
        if (K != DiskGame::Kind::Model) return;
        Counter("time_model_read_ms") += (size_t)((Times.ModelReadUs - ReadUs) / 1000);
        Counter("time_model_material_textures_ms") += (size_t)((Times.ModelTexturesUs - TexturesUs) / 1000);
        Counter("time_model_translate_ms") += (size_t)((Times.ModelTranslateUs - TranslateUs) / 1000);
    };
    std::vector<bool> Counted(Assets.size(), false);   // as written
    const auto Settle = [&]() {
        if (!Files) return;
        size_t Last = SIZE_MAX;
        for (const auto& [Tag, Why] : Files->Finish())
        {
            if (Tag == Last || !Counted[Tag]) continue;   // one failure per model, counted once
            Last = Tag;
            Kt.Written--;
            T.Fail(ZoneName, K, Assets[Tag].second, Why);
        }
        Files.reset();
    };
    for (size_t N = 0; N < Assets.size(); N++)
    {
        const auto& [Pos, Name] = Assets[N];
        if (!C.Advance(N, Assets.size(), Name))
        {
            Spent();
            Settle();
            return;
        }
        Kt.Seen++;
        std::string Crash;
        int Code = -1;
        if (K == DiskGame::Kind::Model)
        {
            CoDModel_t Model;
            Model.AssetName = ExportNaming::SafeFileName(Name);   // it names the files ("mv/x" is a folder)
            Model.AssetPointer = Live().Addr((uint64_t)Pos);
            const std::string Dir = (fs::path(C.KindDir(K)) / Model.AssetName).string();
            ExportWriters::MakeDirs(Dir);
            Files->Owner(N);
            Code = ExportWriters::ExportModel(Model, Dir, Tex, Crash);
            Counted[N] = Code == static_cast<int>(ExportGameResult::Success);
            if (ListCamos)
            {
                std::string Text;
                const auto Start = std::chrono::steady_clock::now();
                const auto Camos = CamosOf(Name);
                Counter("time_model_camos_ms") += (size_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - Start).count();
                for (const auto& Camo : Camos) Text += Camo.Name + "\t" + Camo.Display + (Camo.Moves ? "\tanimated\n" : "\t\n");
                ExportWriters::WriteBytes(fs::path(Dir) / "camos.txt", reinterpret_cast<const uint8_t*>(Text.data()), Text.size());
            }
        }
        else
        {
            CoDAnim_t Anim;
            Anim.AssetName = Name;
            Anim.AssetPointer = Live().Addr((uint64_t)Pos);
            Code = ExportWriters::ExportAnim(Anim, C.KindDir(K), Crash);
        }
        if (Code == static_cast<int>(ExportGameResult::Success)) Kt.Written++;
        else if (K == DiskGame::Kind::Model && Code == static_cast<int>(ExportGameResult::Placeholder))
            Counter("models_without_lods")++;   // the game's own model has no geometry: nothing to write
        else T.Fail(ZoneName, K, Name, "code " + std::to_string(Code) + (Crash.empty() ? "" : " " + Crash));
    }
    Spent();
    auto Since = std::chrono::steady_clock::now();
    Settle();
    if (K == DiskGame::Kind::Model) Counter("time_model_files_drain_ms") += Ms(Since);
    // written, but with no mesh: a model of bones only (tag_origin), or a mesh its reader missed
    if (K == DiskGame::Kind::Model)
        if (const auto Empty = ExportWriters::TakeEmptyModels(); !Empty.empty())
        {
            Counter("models_without_mesh") += Empty.size();
            std::string Names;
            for (size_t N = 0; N < Empty.size() && N < 8; N++) Names += (N ? ", " : "") + Empty[N];
            T.Warnings.push_back(ZoneName + ": " + std::to_string(Empty.size()) + (Empty.size() == 1 ? " model file holds" : " model files hold") +
                                 " no mesh, bones only: " + Names + (Empty.size() > 8 ? "..." : ""));
        }
    // with char_heads on, the bodies written here with their heads; with char_pieces, those in pieces whole
    const bool Heads = DiskGame::CharacterHeads.Of(C.Settings) != "off", Pieces = DiskGame::CharacterPieces.Of(C.Settings) == "on";
    if (K == DiskGame::Kind::Model && (Heads || Pieces) && !C.Cancelled())
    {
        std::unordered_map<std::string, int64_t> Bodies;
        for (size_t N = 0; N < Assets.size(); N++)
            if (Counted[N]) Bodies.emplace(ExportNaming::Lower(Assets[N].second), Assets[N].first);
        // its own phase, not the last model's time (a map's zones beside read for the characters'
        // facts: 12 s after Modern Warfare 4's mp_rex_m_library, on its last model before)
        if (Pieces)
        {
            C.Working("joining characters with the pieces they wear");
            ExportComplete(Bodies, Tex, C, T);
        }
        if (Heads && !C.Cancelled())
        {
            C.Working("joining characters' bodies with their heads");
            ExportWithHeads(Bodies, Tex, C, T);
        }
        C.Working("");
    }
    C.Advance(Assets.size(), Assets.size());
    if (NotImage) T.Fail(ZoneName, K, "", std::to_string(NotImage) + " texture slots point at no image, left out");
    Since = std::chrono::steady_clock::now();
    if (!TextureNames.empty()) ExportTextures(TextureNames, C, T);
    if (K == DiskGame::Kind::Model) Counter("time_model_textures_ms") += Ms(Since);
}

std::unique_ptr<DiskGame::IDiskZone> ZonekitZone::OtherZone(const std::string& Other) const
{
    std::string Error;
    return OpenerGame != nullptr && OpenerOptions ? OpenerGame->Open(Other, *OpenerOptions, Error) : nullptr;
}

ZonekitZone::HeldModels ZonekitZone::ModelsHeld() const
{
    using DiskGame::Kind;
    HeldModels Held;
    for (const auto& I : R.Instances)
    {
        if (!OwnerIs(I, ModelType())) continue;
        const std::string Name = AssetName(Kind::Model, I.Pos);
        if (Unwritable(Kind::Model, I.Pos) != nullptr || IsReference(Kind::Model, Name, I.Pos)) continue;
        Held.try_emplace(ExportNaming::Lower(Name), I.Pos, Name);
    }
    return Held;
}

const std::pair<int64_t, std::string>* ZonekitZone::Holding(HeldModels& Held, const std::string& Name)
{
    const std::string Key = ExportNaming::Lower(Name);
    if (const auto H = Held.find(Key); H != Held.end()) return &H->second;
    std::string Shown;
    const int64_t Pos = ModelBeside(Key, Shown);
    return Pos >= 0 && !Shown.empty() ? &Held.try_emplace(Key, Pos, Shown).first->second : nullptr;
}

void ZonekitZone::ExportComplete(const std::unordered_map<std::string, int64_t>& Bodies, const ExportWriters::ModelTextures& Tex,
                                 const DiskGame::Context& C, DiskGame::Totals& T)
{
    using DiskGame::Kind;
    using Json = nlohmann::ordered_json;
    std::map<std::string, std::vector<WornPiece>> Worn;
    for (const auto& [Body, Pos] : Bodies)
        if (Body.find("_head") != std::string::npos) continue;   // a head sharing its body's data wears nothing
        else if (auto P = WornPieces(Pos); !P.empty()) Worn.emplace(Body, std::move(P));
    if (Worn.empty()) return;
    HeldModels Held = ModelsHeld();
    auto Pairs = CharacterHeads();
    std::vector<std::string> Unpaired;
    for (const auto& [Body, Pieces] : Worn)
        if (std::none_of(Pairs.begin(), Pairs.end(), [&](const auto& P) { return P.first == Body; })) Unpaired.push_back(Body);
    if (!Unpaired.empty() && DiskGame::CharacterHeads.Of(C.Settings) != "off")
        for (const auto& [Body, Heads] : CharacterHeadsElsewhere(Unpaired)) ::CharacterHeads::Add(Pairs, Body, Heads);
    for (auto& [Body, Pieces] : Worn)
    {
        if (C.Cancelled()) return;
        const auto B = Held.find(Body);
        if (B == Held.end()) continue;
        const std::string Shown = B->second.second, Name = ExportNaming::SafeFileName(Shown);
        // its head too, when its character has one that is no piece already
        if (const auto P = std::find_if(Pairs.begin(), Pairs.end(), [&](const auto& X) { return X.first == Body; }); P != Pairs.end() && !P->second.empty())
            if (std::none_of(Pieces.begin(), Pieces.end(), [&](const WornPiece& W) { return ExportNaming::Lower(W.Name) == P->second.front(); }))
                Pieces.insert(Pieces.begin(), { P->second.front(), "" });
        std::vector<CoDModel_t> Parts(1);
        Parts[0].AssetName = Name;
        Parts[0].AssetPointer = Live().Addr((uint64_t)Bodies.at(Body));
        std::vector<std::string> Tags(1);
        Json List = Json::array(), Missing = Json::array();
        std::string Lost;
        for (WornPiece& W : Pieces)
        {
            if (W.Name.starts_with(',')) W.Name.erase(0, 1);   // a model another zone holds, as its stub here is named
            const auto* H = Holding(Held, W.Name);
            if (H == nullptr)
            {
                Missing.push_back(W.Name);
                Lost += (Lost.empty() ? "" : ", ") + W.Name;
                continue;
            }
            Parts.emplace_back();
            Parts.back().AssetName = ExportNaming::SafeFileName(H->second);
            Parts.back().AssetPointer = Live().Addr((uint64_t)H->first);
            Tags.push_back(W.Tag);
            List.push_back({ { "model", Parts.back().AssetName } });
            if (!W.Tag.empty()) List.back()["tag"] = W.Tag;
        }
        if (!Lost.empty())
        {
            Counter("models_complete_pieces_elsewhere") += Missing.size();
            T.Warnings.push_back(ZoneName + ": " + Shown + " wears " + std::to_string(Missing.size()) + (Missing.size() == 1 ? " piece" : " pieces") +
                                 " no zone read here holds, left out of its _COMPLETE model: " + Lost);
        }
        if (Parts.size() == 1) continue;   // none of them: the body alone, as it is
        const fs::path Dir = fs::path(C.KindDir(Kind::Model)) / Name;
        const std::string Joined = Name + "_COMPLETE";
        size_t Read = 0;
        std::string Crash;
        // each piece is bound in its own space, its root the bone it hangs from
        const int Code = ExportWriters::ExportComposite(Joined, Parts, Dir.string(), Tex, Read, Crash, 1, Tags);
        if (Code == static_cast<int>(ExportGameResult::Placeholder))
        {
            if (Read < Parts.size()) T.Warnings.push_back(ZoneName + ": " + Shown + "'s pieces hang from bones it does not have: no _COMPLETE model");
            continue;
        }
        if (Code == static_cast<int>(ExportGameResult::Success) && Read == Parts.size()) Counter("models_complete_written")++;
        else T.Fail(ZoneName, Kind::Model, Joined, "whole character: code " + std::to_string(Code) + ", parts read " + std::to_string(Read) + " of " +
                                                       std::to_string(Parts.size()) + (Crash.empty() ? "" : " " + Crash));
        // what it is made of, which the Library says beside it
        Json J{ { "model", Name }, { "parts", std::move(List) } };
        if (!Missing.empty()) J["missing"] = std::move(Missing);
        const std::string Text = J.dump(1, '\t') + "\n";
        if (!ExportWriters::WriteBytes(Dir / (Joined + ".parts.json"), reinterpret_cast<const uint8_t*>(Text.data()), Text.size()))
            T.Fail(ZoneName, Kind::Model, Joined, "parts write failed");
    }
}

void ZonekitZone::ExportWithHeads(const std::unordered_map<std::string, int64_t>& Bodies, const ExportWriters::ModelTextures& Tex,
                                  const DiskGame::Context& C, DiskGame::Totals& T)
{
    using DiskGame::Kind;
    const bool Every = DiskGame::CharacterHeads.Of(C.Settings) == "all";
    if (Bodies.empty()) return;
    auto Pairs = CharacterHeads();
    // the models this zone holds whole, by lower-case name (a head need not be asked for)
    HeldModels Held = ModelsHeld();
    // the bodies exported here that no character of this zone pairs: their characters elsewhere
    std::vector<std::string> Unpaired;
    for (const auto& [Body, Pos] : Bodies)
        if (Held.count(Body) && std::none_of(Pairs.begin(), Pairs.end(), [&](const auto& P) { return P.first == Body; })) Unpaired.push_back(Body);
    if (!Unpaired.empty())
    {
        std::sort(Unpaired.begin(), Unpaired.end());
        for (const auto& [Body, Heads] : CharacterHeadsElsewhere(Unpaired))
        {
            ::CharacterHeads::Add(Pairs, Body, Heads);
            Counter("models_with_heads_paired_elsewhere")++;
        }
    }
    if (Pairs.empty()) return;
    for (const auto& [Body, Heads] : Pairs)
    {
        const auto B = Bodies.find(Body);
        const auto BodyHeld = Held.find(Body);
        if (B == Bodies.end() || BodyHeld == Held.end()) continue;
        bool Any = false;
        for (const auto& Head : Heads)
        {
            auto H = Held.find(Head);
            if (H == Held.end())
            {
                // in another zone: served beside this one (its zone loaded), when the game can
                std::string Shown;
                if (const int64_t Pos = ModelBeside(Head, Shown); Pos >= 0 && !Shown.empty())
                {
                    H = Held.try_emplace(Head, Pos, Shown).first;
                    Counter("models_with_heads_head_beside")++;
                }
            }
            if (H == Held.end())
            {
                Counter("models_with_heads_head_elsewhere")++;
                continue;
            }
            const std::string Joined = ExportNaming::SafeFileName(BodyHeld->second.second) + "+" + ExportNaming::SafeFileName(H->second.second);
            std::vector<CoDModel_t> Parts(2);
            Parts[0].AssetName = ExportNaming::SafeFileName(BodyHeld->second.second);
            Parts[0].AssetPointer = Live().Addr((uint64_t)B->second);
            Parts[1].AssetName = ExportNaming::SafeFileName(H->second.second);
            Parts[1].AssetPointer = Live().Addr((uint64_t)H->second.first);
            const std::string Dir = (fs::path(C.KindDir(Kind::Model)) / Joined).string();
            ExportWriters::MakeDirs(Dir);
            size_t Read = 0;
            std::string Crash;
            // the head is bound in its own space (MW2's: j_spine4 its origin): moved onto the body's
            const int Code = ExportWriters::ExportComposite(Joined, Parts, Dir, Tex, Read, Crash, 1);
            if (Code == static_cast<int>(ExportGameResult::Success) && Read == 2) Counter("models_with_heads_written")++;
            else T.Fail(ZoneName, Kind::Model, Joined, "body with head: code " + std::to_string(Code) + ", parts read " + std::to_string(Read) +
                                                          (Crash.empty() ? "" : " " + Crash));
            Any = true;
            if (!Every) break;
        }
        if (!Any) Counter("models_with_heads_no_head_here")++;
    }
}

void ZonekitZone::ExportTextures(const std::set<std::string>& Names, const DiskGame::Context& C, DiskGame::Totals& T)
{
    using DiskGame::Kind;
    auto Only = std::make_shared<DiskGame::Selection>();
    for (const auto& N : Names) Only->insert({ Kind::Image, N });
    DiskGame::Context Tex = C;
    Tex.Only = std::move(Only);
    Tex.Kinds = { Kind::Image };
    DiskGame::Selection Met;
    Tex.OnWanted = [&](const DiskGame::AssetId& A) {
        Met.insert(A);
        if (C.OnWanted) C.OnWanted(A);
    };
    DiskGame::Totals Own;   // counted as textures, not as the run's images
    Export(Kind::Image, Tex, Own);
    const auto& Img = Own.Kinds[Kind::Image];
    Counter("textures") += Names.size();
    Counter("textures_written") += Img.Written + Img.Linked + Img.Known;
    T.Failures.insert(T.Failures.end(), Own.Failures.begin(), Own.Failures.end());
    T.Absent.insert(T.Absent.end(), Own.Absent.begin(), Own.Absent.end());
    // not in this zone at all: the zone that defines it gives it
    for (const auto& N : Names)
        if (!Met.count({ Kind::Image, N })) C.Needs(Kind::Image, N);
}

int64_t ZonekitZone::Root(const char* Type) const
{
    for (const auto& I : R.Instances)
        if (I.Parent < 0 && OwnerIs(I, Type)) return I.Pos;
    return -1;
}

bool ZonekitZone::Lists(const char* Type) const
{
    return Partial ? Listed.count(Type) > 0 : Root(Type) >= 0;
}

std::string ZonekitZone::ModelAt(uint64_t Address) const
{
    if (!Session || !Session->Contains(Address)) return std::string();
    const int64_t Pos = (int64_t)(Address - Session->Origin());
    const std::string Name = AssetName(DiskGame::Kind::Model, Pos);
    return IsReference(DiskGame::Kind::Model, Name, Pos) ? Referenced(DiskGame::Kind::Model, Name) : Name;
}

void ZonekitZone::AddStaticModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, int64_t Array,
                                  uint32_t Count, int64_t Stride, int64_t ModelField, int64_t Placement)
{
    const auto& Img = Image();
    for (uint32_t K = 0; Array >= 0 && K < Count; K++)
    {
        const int64_t Rec = Array + (int64_t)K * Stride;
        const uint64_t Address = PointerAt(Rec + ModelField);
        const std::string ModelName = ModelAt(Address);
        if (ModelName.empty()) continue;
        Maps::Instance In;
        In.Name = "smodel_" + std::to_string(K);
        In.LightIndex = K;
        In.Model = ModelName;
        for (int J = 0; J < 3; J++) In.Origin[J] = At<float>(Img, Rec + Placement + J * 4);
        for (int J = 0; J < 9; J++) In.Axis[J] = At<float>(Img, Rec + Placement + 12 + J * 4);
        In.Scale = At<float>(Img, Rec + Placement + 48);
        Scene.StaticInstances.push_back(In);
        Models.emplace(ModelName, Address);
    }
}

void ZonekitZone::NameModelProbes(Maps::MapScene& Scene, int64_t Array, int64_t Stride, int64_t Field) const
{
    for (Maps::Instance& In : Scene.StaticInstances)
        if (Array >= 0 && In.Name.rfind("smodel_", 0) == 0)
            In.Probe = At<uint8_t>(Image(), Array + (int64_t)std::strtoul(In.Name.c_str() + 7, nullptr, 10) * Stride + Field);
}

void ZonekitZone::AddVehicleModels(const Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
{
    std::vector<Maps::Entity> Ents;
    if (Scene.MapEnts.empty() || !Maps::ParseEntities(Scene.MapEnts, Ents)) return;
    std::set<std::string> Named;
    for (const auto& E : Ents)
    {
        const auto Class = E.find("classname");
        const auto M = E.find("model");
        if (Class == E.end() || Class->second.rfind("script_vehicle", 0) != 0) continue;
        if (M != E.end() && !M->second.empty() && M->second[0] != '*' && M->second[0] != '?' && !Models.count(M->second))
            Named.insert(M->second);
    }
    for (const auto& I : Walk().Instances)
    {
        if (Named.empty()) break;
        if (I.Parent >= 0 || !OwnerIs(I, ModelType())) continue;
        const std::string Name = ModelAt(Live().Origin() + I.Pos);
        if (Named.erase(Name) == 0) continue;
        Models.emplace(Name, Live().Origin() + I.Pos);
        Counter("map_vehicle_models")++;
    }
    Counter("map_vehicle_models_elsewhere") += Named.size();
}

void ZonekitZone::AddDestructibles(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
{
    std::vector<Maps::Entity> Ents;
    if (Scene.MapEnts.empty() || !Maps::ParseEntities(Scene.MapEnts, Ents)) return;
    const auto Is = [](const Maps::Entity& E) {
        const auto Class = E.find("classname"), M = E.find("model");
        return E.count("destructibledef") && Class != E.end() && Class->second == "script_model" && M != E.end() && !M->second.empty() && M->second[0] != '*';
    };
    if (std::none_of(Ents.begin(), Ents.end(), Is)) return;
    std::map<std::string, uint64_t> Held;
    std::map<std::string, std::string> Whole;   // a definition's model
    const uint64_t Zone = Live().Origin();
    // A whole destructible shows each of its pieces' first stage alone (DestructiblePiece, 0x138 bytes,
    // five stages of 0x30, each naming its bone first; 0x124 the mask of the bones they name): its
    // model's other stages' bones, not those under them (nuketown's car 2 keeps bodywork there)
    const auto Broken = [&](int64_t Def, uint64_t Model) {
        std::set<uint16_t> First, Every;
        const uint32_t Pieces = At<uint32_t>(Image(), Def + 0xc);
        const int64_t List = (int64_t)(PointerAt(Def + 0x10) - Zone), Names = (int64_t)(PointerAt((int64_t)(Model - Zone) + 8) - Zone);
        if (!Live().Contains(PointerAt(Def + 0x10)) || !Live().Contains(Zone + (uint64_t)Names)) return;
        for (uint32_t P = 0; P < Pieces && P < 256; P++)
            for (int K = 0; K < 5; K++)
            {
                const uint16_t Bone = At<uint16_t>(Image(), List + (int64_t)P * 0x138 + (int64_t)K * 0x30);
                if (K == 0) First.insert(Bone);
                if (Bone != 0) Every.insert(Bone);
            }
        auto& Hidden = Scene.HiddenBones[ModelAt(Model)];
        for (uint32_t B = 0; B < Image()[(size_t)(Model - Zone) + 4]; B++)
            if (const uint16_t Name = At<uint16_t>(Image(), Names + (int64_t)B * 2); Every.count(Name) && !First.count(Name)) Hidden.insert(B);
    };
    std::map<std::string, int64_t> Defs;
    for (const auto& I : Walk().Instances)
    {
        if (I.Parent >= 0) continue;
        if (OwnerIs(I, ModelType())) Held.emplace(ModelAt(Live().Origin() + I.Pos), Live().Origin() + I.Pos);
        else if (OwnerIs(I, "destructibledef")) Whole.emplace(StringAt(PointerAt(I.Pos)), ModelAt(PointerAt(I.Pos + 4))), Defs.emplace(StringAt(PointerAt(I.Pos)), I.Pos);
    }
    for (size_t K = 0; K < Ents.size(); K++)
    {
        const Maps::Entity& E = Ents[K];
        if (!Is(E)) continue;
        const auto Def = Whole.find(E.at("destructibledef"));
        auto Model = Def == Whole.end() ? Held.end() : Held.find(Def->second);
        if (Model == Held.end()) Model = Held.find(E.at("model"));
        else Broken(Defs.at(Def->first), Model->second);
        Counter(Model == Held.end() ? "map_destructibles_elsewhere" : "map_destructibles")++;
        if (Model == Held.end()) continue;
        Maps::Instance In;
        In.Name = "destructible_" + std::to_string(K);
        In.Model = Model->first;
        float Angles[3] = { 0, 0, 0 };
        Maps::EntityFloats(E, "origin", In.Origin, 3);
        if (Maps::EntityFloats(E, "angles", Angles, 3)) Maps::AnglesToAxis(Angles, In.Axis);
        Maps::EntityFloats(E, "modelscale", &In.Scale, 1);
        Scene.DynamicInstances.push_back(In);
        Models.insert(*Model);
    }
}

void ZonekitZone::AddMapEnts(Maps::MapScene& Scene, const char* Type)
{
    // zone-level, else inside another asset (CoD4, World at War: the clipMap_t's)
    int64_t Ents = Root(Type);
    for (size_t K = 0; Ents < 0 && K < R.Instances.size(); K++)
        if (OwnerIs(R.Instances[K], Type)) Ents = R.Instances[K].Pos;
    if (Ents >= 0) Scene.MapEnts = StringAt(PointerAt(Ents + Rules().PointerSize));
}

Maps::ClipSource ZonekitZone::ClipSource() const
{
    Maps::ClipSource Src;
    Src.Image = &Image();
    Src.PointerSize = Rules().PointerSize;
    Src.Off = [this](uint64_t Address) { return Off(Address); };
    Src.String = [this](uint64_t Address) { return StringAt(Address); };
    return Src;
}

bool ZonekitZone::AddTriggers(Maps::MapScene& Scene, int64_t At, const char* Type, const Maps::TriggerLayout& L)
{
    int64_t Ents = Root(Type);
    for (size_t K = 0; Ents < 0 && K < R.Instances.size(); K++)
        if (OwnerIs(R.Instances[K], Type)) Ents = R.Instances[K].Pos;
    if (Ents < 0) return false;
    return Maps::ReadTriggers(Scene.Collision, ClipSource(), Ents + At, L);
}

void ZonekitZone::AddNavigation(Maps::MapScene& Scene, const char* Type, int Buffers, int64_t Count, int64_t Pointer, int64_t Stride,
                                bool LastPoints)
{
    const auto& Img = Image();
    uint32_t Instance = 0;
    for (const auto& I : R.Instances)
    {
        if (I.Parent >= 0 || !OwnerIs(I, Type)) continue;
        for (int K = 0; K < Buffers; K++)
        {
            const int64_t Field = I.Pos + Count + K * Stride;
            const int64_t Items = std::max<int64_t>(At<int32_t>(Img, Field), 0);
            const int64_t Data = Off(At<uint64_t>(Img, Field + Pointer));
            const bool Points = LastPoints && K == Buffers - 1;
            const int64_t Size = Items * (Points ? 12 : 1);
            if (Data < 0 || Size <= 0 || Data + Size > (int64_t)Img.size()) continue;
            Maps::NavBuffer B;
            B.Asset = Type, B.Instance = Instance, B.Field = (uint32_t)K, B.Points = Points;
            B.Bytes.assign(Img.data() + Data, Img.data() + Data + Size);
            Scene.Navigation.push_back(std::move(B));
        }
        Instance++;
    }
}

bool ZonekitZone::AddCollision(Maps::MapScene& Scene, const std::vector<const char*>& Types, const Maps::ClipLayout& L)
{
    int64_t Clip = -1;
    for (size_t K = 0; Clip < 0 && K < Types.size(); K++) Clip = Root(Types[K]);
    if (Clip < 0) return false;
    Maps::ClipSource Src;
    Src.Image = &Image();
    Src.PointerSize = Rules().PointerSize;
    Src.Off = [this](uint64_t Address) { return Off(Address); };
    // a back reference left as the game stores it: the place an earlier read filled
    std::unique_ptr<ZoneTables::BlockMap> Memory;
    if (L.BackRefs)
    {
        Memory = std::make_unique<ZoneTables::BlockMap>(R);
        Src.Off = [this, &Memory](uint64_t Address) {
            if (const int64_t Pos = Off(Address); Pos >= 0) return Pos;
            int Block = 0;
            int64_t Offset = 0, Pos = -1;
            if (!Rules().DecodeRef(Address, Block, Offset) || !Memory->ZonePos(Block, Offset, Pos)) return (int64_t)-1;
            return Pos;
        };
    }
    Src.String = [this](uint64_t Address) { return StringAt(Address); };
    std::map<std::string, size_t> Unread;
    const bool Read = Maps::ReadCollision(Scene.Collision, Src, Clip, L, Unread);
    for (const auto& [Key, N] : Unread) Counter("map_" + Key) += N;
    return Read;
}

namespace
{
    // The live readers read the vertices' colours while it lives, when On (MapModelColors)
    struct VertexColorsRead
    {
        explicit VertexColorsRead(bool On) : On(On) { if (On) SettingsManager::SetRunSetting("exportvtxcolor", "true"); }
        ~VertexColorsRead() { if (On) SettingsManager::ClearRunSetting("exportvtxcolor"); }
        VertexColorsRead(const VertexColorsRead&) = delete;
        VertexColorsRead& operator=(const VertexColorsRead&) = delete;
        const bool On;
    };

    void WhitenUntinted(Maps::MapScene& Scene, const std::string& Model, const std::function<bool(const Maps::Material&)>& Tints)
    {
        const auto It = Scene.Models.find(Model);
        if (It == Scene.Models.end()) return;
        for (Maps::Surface& S : It->second.Surfaces)
        {
            const auto Mat = Scene.Materials.find(S.Material);
            if (Mat == Scene.Materials.end() || Tints(Mat->second)) continue;
            for (Maps::Vertex& V : S.Vertices) V.Color[0] = V.Color[1] = V.Color[2] = 255;
        }
    }
}

// The models of the map that this zone only names, read in the zones that define them, this one parked
namespace
{
    // the materials whose surfaces keep the colours their model's vertices have: those drawn by them, all of them
    // when the user asks for the colours (exportvtxcolor)
    std::function<bool(const XMaterial_t&)> ColoredBy(const Materials::IAdapter& Adapter)
    {
        if (SettingsManager::GetSetting("exportvtxcolor", "true") == "true") return nullptr;
        return [&Adapter, Known = std::make_shared<std::unordered_map<std::string, bool>>()](const XMaterial_t& M) {
            if (M.Vertices != XMaterial_t::VertexUse::Unknown) return true;   // its reader kept what its shader reads (DrawnColors)
            const auto [It, New] = Known->try_emplace(M.MaterialName, false);
            if (New) It->second = Materials::ReadsVertexColors(Adapter.Describe(LiveExport::SourceOf(M)));
            return It->second;
        };
    }
}

void ZonekitZone::AddModelsElsewhere(Maps::MapScene& Scene, std::set<std::string>& Names, const DiskGame::Context& C)
{
    using DiskGame::Kind;
    if (Names.empty() || (MapModelZones().empty() && !C.ReadElsewhere) || !Park()) return;
    size_t Added = 0;
    const VertexColorsRead ByGame(MapModelColors());   // (before ColoredBy, which then keeps them all)
    const MeshDecode::MapColors Keep;
    const auto Colors = ColoredBy(Materials::AdapterFor(LiveGame().Engine()));
    const auto ReadFrom = [&](DiskGame::IDiskZone& Other) {
        auto* Z = dynamic_cast<ZonekitZone*>(&Other);
        if (Z == nullptr) return;
        std::map<std::string, std::string> ByKey;
        for (const auto& N : Names) ByKey.emplace(ExportNaming::Lower(N), N);
        for (const auto& I : Z->Walk().Instances)
        {
            if (!Z->OwnerIs(I, Z->ModelType())) continue;
            const std::string Name = Z->AssetName(Kind::Model, I.Pos);
            const auto It = ByKey.find(ExportNaming::Lower(Name));
            if (It == ByKey.end() || !Names.count(It->second) || Z->IsReference(Kind::Model, Name, I.Pos)) continue;
            CoDModel_t Model;
            Model.AssetName = ExportNaming::SafeFileName(It->second);
            Model.AssetPointer = Z->Live().Addr((uint64_t)I.Pos);
            ExportWriters::LiveModel Read;
            std::string Crash;
            if (ExportWriters::ReadModel(Model, Read, Crash) != 0) continue;
            if (const auto Bones = Scene.HiddenBones.find(It->second); Bones != Scene.HiddenBones.end())
                if (const size_t Broken = Maps::HideBones(Read, Bones->second)) Counter("map_destructible_faces_hidden") += Broken;
            if (!Maps::AddModel(Scene, It->second, Read, [Z](const XMaterial_t& M) { return Z->MaterialDrawn(M); }, nullptr, Colors)) continue;
            if (ByGame.On) WhitenUntinted(Scene, It->second, [this](const Maps::Material& M) { return VertexRgbTints(M); });
            Names.erase(It->second);
            Added++;
        }
    };
    for (const auto& Path : MapModelZones())
    {
        if (Names.empty()) break;
        if (const auto Other = OtherZone(Path)) ReadFrom(*Other);
    }
    if (!Names.empty() && C.ReadElsewhere)
    {
        DiskGame::Selection Wanted;
        for (const auto& N : Names) Wanted.insert({ Kind::Model, N });
        C.ReadElsewhere(*this, Wanted, [&](DiskGame::IDiskZone& Other, DiskGame::Selection& Left) {
            ReadFrom(Other);
            std::erase_if(Left, [&](const DiskGame::AssetId& A) { return Names.count(A.Name) == 0; });
        });
    }
    Resume();
    if (Added) Counter("map_models_from_elsewhere") += Added;
}

// The level as one .glb (MapGlbWriter): what the game's ReadMap reads, the placed models through
// the live model reader, their textures through the image kind (the zone's own, the rest needed
// from the zones that define them) and, after the run's dependencies, copied as PNG for glTF.
void ZonekitZone::ExportMap(const DiskGame::Context& C, DiskGame::Totals& T)
{
    using DiskGame::Kind;
    auto& Kt = T.Kinds[Kind::Map];
    Maps::MapScene Scene;
    std::map<std::string, uint64_t> Models;
    // map_ms_<stage>: where the map's time goes, in the report
    auto Since = std::chrono::steady_clock::now();
    const auto Stage = [&](const char* Name) {
        const auto Now = std::chrono::steady_clock::now();
        Counter(std::string("map_ms_") + Name) += (size_t)std::chrono::duration_cast<std::chrono::milliseconds>(Now - Since).count();
        Since = Now;
    };
    if (!ReadMap(Scene, Models) || !C.Wants(Kind::Map, Scene.Name)) return;
    Stage("read");
    if (DiskGame::MapContent.Of(C.Settings) == "terrain") Maps::KeepTerrain(Scene, Models);
    // the materials of an earlier export alone: the models are read for theirs, nothing is bent, laid or lit
    const bool MaterialsAgain = DiskGame::MapContent.Of(C.Settings) == "materials";
    Maps::KeepEffects(Scene, DiskGame::MapEffects.Of(C.Settings));
    Kt.Seen++;
    const Materials::IAdapter& Adapter = Materials::AdapterFor(LiveGame().Engine());
    Scene.Game = Adapter.Name();

    // each placed model once; one this zone only names is exported from the zone defining it
    size_t N = 0;
    std::set<std::string> Elsewhere;   // and those held here without a mesh
    std::optional<VertexColorsRead> ByGame(std::in_place, MapModelColors());   // (before ColoredBy, which then keeps them all)
    const MeshDecode::MapColors Keep;
    const auto Colors = ColoredBy(Adapter);
    for (const auto& [Name, Address] : Models)
    {
        if (!C.Advance(N++, Models.size(), Name)) return;
        const int64_t Pos = Live().Contains(Address) ? (int64_t)(Address - Live().Origin()) : -1;
        if (Pos < 0 || IsReference(Kind::Model, AssetName(Kind::Model, Pos), Pos))
        {
            if (!MaterialsAgain) C.Needs(Kind::Model, Name);
            Counter("map_models_elsewhere")++;
            Elsewhere.insert(Name);
            continue;
        }
        CoDModel_t Model;
        Model.AssetName = ExportNaming::SafeFileName(Name);
        Model.AssetPointer = Address;
        ExportWriters::LiveModel Read;
        std::string Crash;
        const int Code = ExportWriters::ReadModel(Model, Read, Crash);
        size_t Hidden = 0, Broken = 0;
        if (const auto Bones = Scene.HiddenBones.find(Name); Code == 0 && Bones != Scene.HiddenBones.end())
            if (Broken = Maps::HideBones(Read, Bones->second); Broken) Counter("map_destructible_faces_hidden") += Broken;
        const bool Added = Code == 0 && Maps::AddModel(Scene, Name, Read, [this](const XMaterial_t& M) { return MaterialDrawn(M); }, &Hidden, Colors);
        if (Hidden) Counter("map_model_faces_not_drawn") += Hidden;
        if (Added && ByGame->On) WhitenUntinted(Scene, Name, [this](const Maps::Material& M) { return VertexRgbTints(M); });
        if (Added) continue;
        Counter("map_models_unread")++;
        if (Code >= 0 && Hidden + Broken == 0) Elsewhere.insert(Name);   // (its faces left out on purpose: none to look for)
        if (Code < 0) T.Fail(ZoneName, Kind::Map, Name, "model " + Crash);
    }
    ByGame.reset();
    Stage("models");
    AddModelsElsewhere(Scene, Elsewhere, C);
    if (!Elsewhere.empty())
    {
        Counter("map_models_missing") += Elsewhere.size();
        std::string Some;
        size_t Said = 0;
        for (const auto& Name : Elsewhere)
            if (Said++ < 5) Some += (Some.empty() ? "" : ", ") + Name;
        T.Warnings.push_back(ZoneName + ": map " + Scene.Name + ": " + std::to_string(Elsewhere.size()) +
                             " models it places have no mesh in the zones read, their objects are empty: " + Some + (Elsewhere.size() > 5 ? "..." : ""));
    }
    Stage("models_elsewhere");
    if (const size_t Unplaced = MaterialsAgain ? 0 : Maps::BendSplines(Scene, Counters))
        T.Warnings.push_back(ZoneName + ": map " + Scene.Name + ": " + std::to_string(Unplaced) +
                             " models laid along splines not placed (how the game bends them is not read): hidden, under splines_unplaced");
    Stage("splines");
    C.Advance(Models.size(), Models.size());
    if (!Scene.Decals.empty())
    {
        // the decals the game projects, on what it draws whole
        Counter("map_projected_decals") += Scene.Decals.size();
        for (const auto& D : Scene.Decals)
            if (const auto M = Scene.Materials.find(D.Material); M != Scene.Materials.end()) M->second.Projected = true;
        if (MaterialsAgain) Scene.Decals.clear();
    }
    if (!Scene.Decals.empty())
    {
        // (one that writes no colour changes the normals and the gloss under it: drawn as nothing here)
        const size_t All = Scene.Decals.size();
        std::erase_if(Scene.Decals, [&](const Maps::DecalBox& D) {
            const auto M = Maps::DescribeMaterial(Scene, D.Material, Adapter, {}).second;
            return M.NormalOnly && M.Darken.Empty();
        });
        Counter("map_projected_decals_no_colour") += All - Scene.Decals.size();
        Counter("map_projected_decals_shown") += Maps::ProjectDecals(Scene, [&](const std::string& Name) {
            const auto D = Maps::DescribeMaterial(Scene, Name, Adapter, {}).second;
            return D.Alpha != Materials::AlphaMode::Blend && !D.NormalOnly && !D.Water.On && !D.Additive && !D.Multiply;
        });
        Scene.Decals.clear();
        Stage("decals");
    }

    // map_textures none: the geometry alone, no image read, filled or written (WriteMapFiles
    // drops the scene's images)
    const std::string Stem = (std::filesystem::path(C.KindDir(Kind::Map)) / ExportNaming::SafeFileName(ZoneName)).string();
    if (DiskGame::MapTextures.Of(C.Settings) == "none")
    {
        if (Maps::WriteMapFiles(Scene, {}, nullptr, std::string(), Stem, Adapter, ZoneName, C, T, Counters)) Kt.Written++;
        return;
    }

    // a material the level names only (",name": no image slot) gets the images of the material it
    // stands for, this zone's or another's, as a model's do (HeaderFiller)
    if (ExporterOf(Kind::Image) != nullptr)
        if (const auto Fill = HeaderFiller(C))
        {
            std::vector<XMaterial_t> Filled;
            std::set<std::string> Undrawn;
            for (const auto& [MatName, Mat] : Scene.Materials)
            {
                if (!Mat.Textures.empty()) continue;
                XMaterial_t X(0);
                X.MaterialName = MatName, X.AssetName = Mat.AssetName, X.TechsetName = Mat.Techset, X.Constants = Mat.Constants, X.SortKey = Mat.SortKey, X.LiesOnOthers = Mat.LiesOnOthers;
                Fill(X);
                if (!MaterialDrawn(X)) Undrawn.insert(MatName);
                else if (!X.Images.empty()) Filled.push_back(std::move(X));
            }
            for (const auto& X : Filled)
            {
                Scene.Materials.erase(X.MaterialName);
                Maps::AddMaterial(Scene, X);
            }
            // one that the zone defining it says is never drawn: its surfaces are left out, as this zone's own
            if (const size_t Faces = Maps::DropMaterials(Scene, Undrawn)) Counter("map_model_faces_not_drawn") += Faces;
        }

    CompleteMapMaterials(Scene);
    Stage("materials");

    // a sky model drawing a cube toward the view (Black Ops II): the cube is the sky's image too
    if (Scene.Sky.Image.empty()) Scene.Sky.Image = Maps::SkyCubeOfModel(Scene, Scene.Sky.Look);

    // the textures as the image kind names them (",name" is name), written by it
    std::map<std::string, std::string> Renamed;
    // (an image the reader made, its PNG bytes at hand, keeps its name: WriteMapFiles writes it)
    for (const auto& [Name, Img] : Scene.Images) Renamed[Name] = Img.Png.empty() ? Referenced(Kind::Image, Name) : Name;
    std::map<std::string, Maps::Image> Images;
    for (auto& [MatName, Mat] : Scene.Materials)
    {
        Mat.ColorMap = Mat.ColorMap.empty() ? Mat.ColorMap : Renamed[Mat.ColorMap];
        for (auto& Tx : Mat.Textures) Tx.Image = Renamed[Tx.Image];
    }
    std::set<std::string> Names;
    for (const auto& [From, To] : Renamed)
        if (!To.empty() && Scene.Images[From].Png.empty()) Names.insert(To);
    const std::string Ext = Textures(C).Extension;
    const std::filesystem::path ImageDir = C.KindDir(Kind::Image);
    const auto FileOf = [&](const std::string& Name) { return (ImageDir / (ExportNaming::SafeFileName(Name) + Ext)).string(); };
    // the sky's cube made a panorama as the image kind writes it (MapSky.h), here or in the zone
    // that defines it
    if (!Scene.Sky.Image.empty()) Scene.Sky.Image = Renamed[Scene.Sky.Image];
    if (!Scene.Sky.Image.empty())
    {
        if (const Maps::WorldspawnSky Ws = Maps::SkyOfWorldspawn(Scene); Ws.Turn != 0 && !Scene.Sky.Look.TurnOfMaterial) Scene.Sky.Look.Turn = Ws.Turn;
        Scene.Sky.Panorama = Maps::SkyPanoramaFile(C.KindDir(Kind::Map), Scene.Sky.Image).string();
        Maps::WatchSky(FileOf(Scene.Sky.Image), Scene.Sky.Panorama, Scene.Sky.Look);
    }
    std::set<std::string> ToWrite = Names;
    if (MaterialsAgain)   // those the earlier export left
        std::erase_if(ToWrite, [&](const std::string& Name) {
            std::error_code Ec;
            return std::filesystem::is_regular_file(FileOf(Name), Ec);
        });
    if (ExporterOf(Kind::Image) != nullptr && !ToWrite.empty()) ExportTextures(ToWrite, C, T);

    // the files the image kind wrote, then the scene in every enabled format (MapSceneExport.h)
    for (auto& Probe : Scene.Probes) Probe.Image = Renamed[Probe.Image];
    if (Maps::WriteMapFiles(Scene, Names, FileOf, Ext, Stem, Adapter, ZoneName, C, T, Counters)) Kt.Written++;
}

// Localized strings: one key,text CSV per zone (localize/<zone>.csv), a row per entry.
void ZonekitZone::Strings(std::vector<std::pair<std::string, std::string>>& Out) const
{
    for (const auto& I : R.Instances)
    {
        if (I.Parent >= 0 || !OwnerIs(I, LocalizeType())) continue;
        std::string Key, Text;
        LocalizeEntry(I.Pos, Key, Text);
        Out.emplace_back(std::move(Key), std::move(Text));
    }
}

// A stringtable: 64-bit {name, i32 columns 8, i32 rows 0xc, cells 0x10 of 16 bytes (string, hash)},
// 32-bit {name, columns 4, rows 8, cells 0xc of 8 bytes}.
void ZonekitZone::Documents(std::vector<std::pair<std::string, std::string>>& Out) const
{
    const bool Narrow = Rules().PointerSize == 4;
    const int64_t ColsAt = Narrow ? 4 : 8, CellsAt = Narrow ? 0xc : 0x10, Cell = Narrow ? 8 : 16;
    for (const auto& I : R.Instances)
    {
        if (I.Parent >= 0 || !OwnerIs(I, "stringtable")) continue;
        const std::string Name = StringAt(PointerAt(I.Pos));
        if (Name.empty() || Name[0] == ',') continue;
        const int32_t Cols = At<int32_t>(Image(), I.Pos + ColsAt), Rows = At<int32_t>(Image(), I.Pos + ColsAt + 4);
        const int64_t Cells = Off(PointerAt(I.Pos + CellsAt));
        if (Cols <= 0 || Rows <= 0 || Cells < 0 || Cells + (int64_t)Cols * Rows * Cell > (int64_t)Image().size()) continue;
        std::string Csv;
        for (int32_t Row = 0; Row < Rows; Row++)
        {
            for (int32_t K = 0; K < Cols; K++)
                Csv += (K ? "," : "") + StringAt(PointerAt(Cells + ((int64_t)Row * Cols + K) * Cell));
            Csv += '\n';
        }
        Out.emplace_back(Name, std::move(Csv));
    }
}

void ZonekitZone::ExportLocalize(const DiskGame::Context& C, DiskGame::Totals& T)
{
    auto& Kt = T.Kinds[DiskGame::Kind::Localize];
    std::vector<std::pair<std::string, std::string>> All, Rows;
    Strings(All);
    for (auto& [Key, Text] : All)
    {
        if (!C.Wants(DiskGame::Kind::Localize, Key)) continue;
        if (Key.empty())
        {
            Kt.References++;
            continue;
        }
        Kt.Seen++;
        Rows.emplace_back(std::move(Key), std::move(Text));
    }
    if (Rows.empty()) return;
    const fs::path Path = fs::path(C.KindDir(DiskGame::Kind::Localize)) / (ExportNaming::SafeFileName(ZoneName) + ".csv");
    if (ExportWriters::WriteLocalize(Path.string(), Rows, LocalizeCodePage())) Kt.Written += Rows.size();
    else T.Fail(ZoneName, DiskGame::Kind::Localize, ZoneName, "write failed");
}

bool ZonekitZone::BytesAt(uint64_t Address, uint64_t N, std::vector<uint8_t>& Out) const
{
    const int64_t From = Off(Address);
    if (From < 0 || (uint64_t)From + N > Image().size()) return false;
    Out.assign(Image().data() + From, Image().data() + From + N);
    return true;
}

void ZonekitZone::ExportScripts(const DiskGame::Context& C, DiskGame::Totals& T, const Scripts::Vm& Vm,
                                const std::vector<std::pair<const char*, ScriptReader>>& Readers)
{
    using DiskGame::Kind;
    auto& Kt = T.Kinds[Kind::Script];
    std::vector<std::pair<int64_t, const ScriptReader*>> Found;
    for (const auto& I : R.Instances)
        if (I.Parent < 0)
            for (const auto& [Type, Read] : Readers)
                if (OwnerIs(I, Type)) Found.emplace_back(I.Pos, &Read);
    Scripts::Sink Out(C, T, ZoneName, Vm);
    for (size_t N = 0; N < Found.size(); N++)
    {
        const auto [Pos, Read] = Found[N];
        Scripts::Script S;
        S.Name = AssetName(Kind::Script, Pos);
        if (!C.Advance(N, Found.size(), S.Name)) break;
        if (IsReference(Kind::Script, S.Name, Pos))
        {
            Kt.References++;
            continue;
        }
        if (!C.Wants(Kind::Script, S.Name)) continue;
        const std::string Name = S.Name;
        if (!(*Read)(Pos, S))
        {
            Kt.Seen++;
            T.Fail(ZoneName, Kind::Script, Name, "payload not read");
            continue;
        }
        if (!S.Name.empty()) Out.Add(std::move(S));
    }
    C.Advance(Found.size(), Found.size(), std::string("(decompiler)"));
    Out.Finish();
}

bool ZonekitZone::ReadScriptFile(int64_t Pos, Scripts::Script& Out) const
{
    // {name, compressedLen, len, bytecodeLen (u32s after the name), buffer, bytecode (pointer-wide, the
    // first at the next pointer-aligned offset)}: 8 / 0xc / 0x10 / 0x18 / 0x20, or 4 / 8 / 0xc / 0x10 /
    // 0x14 in a 32-bit zone (the original MW3)
    const int64_t P = Rules().PointerSize, Buffer = (P + 0xc + P - 1) / P * P;
    const uint32_t Packed = At<uint32_t>(Image(), Pos + P), Len = At<uint32_t>(Image(), Pos + P + 4),
                   CodeLen = At<uint32_t>(Image(), Pos + P + 8);
    std::vector<uint8_t> Stack, Code;
    if (Packed && !BytesAt(PointerAt(Pos + Buffer), Packed, Stack)) return false;
    if (CodeLen && !BytesAt(PointerAt(Pos + Buffer + P), CodeLen, Code)) return false;
    Out.Bytes = Scripts::GscBin(Packed, Len, Stack, Code);
    Out.Compiled = true;
    return true;
}

void ZonekitZone::ExportsScriptFiles(const Scripts::Vm& Vm)
{
    Exports(DiskGame::Kind::Script, [this, Vm](const DiskGame::Context& C, DiskGame::Totals& T) {
        ExportScripts(C, T, Vm, { { "scriptfile", [this](int64_t Pos, Scripts::Script& S) { return ReadScriptFile(Pos, S); } } });
    });
}

std::string ZonekitZone::NamedAsset(const std::string& Type, int64_t Pos) const
{
    using DiskGame::Kind;
    const std::string T = ExportNaming::Lower(Type);
    for (const auto& [K, Own] : { std::pair<Kind, const char*>{ Kind::Model, ModelType() }, { Kind::Anim, AnimType() } })
        if (T == Own)
        {
            const std::string Name = AssetName(K, Pos);
            return IsReference(K, Name, Pos) ? Referenced(K, Name) : Name;
        }
    const uint64_t H = At<uint64_t>(Image(), Pos) & HashBits();
    if (H == 0) return std::string();
    std::string N = HashName(H);
    if (N.empty()) N = "hash_" + std::format("{:x}", (unsigned long long)H);
    return N;
}

void ZonekitZone::ExportsGdt()
{
    Exports(DiskGame::Kind::Gdt, [this](const DiskGame::Context& C, DiskGame::Totals& T) { ExportGdt(C, T); });
}

std::vector<std::shared_ptr<const Gdt::Type>> ZonekitZone::GdtTypes(std::string& Error) const
{
    // a profile's gdt types, read once: every <profile>/gdt/<type>/ holding a type.jsonc
    using Types = std::vector<std::shared_ptr<const Gdt::Type>>;
    static std::mutex Lock;
    static std::map<std::string, std::pair<Types, std::string>> Loads;
    std::lock_guard<std::mutex> Guard(Lock);
    const std::string& Dir = Loaded->Profile.Dir;
    auto It = Loads.find(Dir);
    if (It == Loads.end())
    {
        std::string Failed;
        Types Read;
        std::vector<fs::path> Folders;
        std::error_code Ec;
        for (const auto& E : fs::directory_iterator(fs::path(Dir) / "gdt", Ec))
            if (E.is_directory() && fs::exists(E.path() / "type.jsonc")) Folders.push_back(E.path());
        std::sort(Folders.begin(), Folders.end());
        for (const auto& F : Folders)
        {
            auto One = Gdt::Type::Load(F.string(), fs::path(Dir).parent_path().string(), Loaded->Profile.TypeNames, Failed);
            if (!One) break;
            Read.push_back(std::move(One));
        }
        if (Read.empty() && Failed.empty()) Failed = "no gdt/<type>/type.jsonc in " + Dir;
        if (!Failed.empty()) Read.clear();
        It = Loads.emplace(Dir, std::make_pair(std::move(Read), Failed)).first;
    }
    Error = It->second.second;
    return It->second.first;
}

Gdt::Memory ZonekitZone::GdtMemory() const
{
    Gdt::Memory M;
    M.Image = &Image();
    M.Off = [this](uint64_t A) { return Off(A); };
    M.AssetName = [this](const std::string& K, int64_t Pos) { return NamedAsset(K, Pos); };
    M.HashName = [this](uint64_t H) { return HashName(H); };
    M.String = [this](uint64_t A) { return StringAt(A); };
    M.ScriptString = [this](uint32_t I) { return I < Slots.size() ? Slots[I] : std::string(); };
    M.AliasName = [this](uint32_t H) { return AliasName(H); };
    M.HashMask = HashBits();
    return M;
}

bool ZonekitZone::ForEachGdtAsset(const std::string& Id, const std::function<void(const Gdt::Type&, const Gdt::Memory&, int64_t)>& Visit,
                                  std::string& Error) const
{
    const auto Types = GdtTypes(Error);
    const auto It = std::find_if(Types.begin(), Types.end(), [&](const auto& G) { return G->Id() == Id; });
    if (It == Types.end())
    {
        if (Error.empty()) Error = "no gdt type " + Id;
        return false;
    }
    const Gdt::Memory M = GdtMemory();
    for (const auto& I : R.Instances)
        if (I.Parent < 0 && OwnerIs(I, (*It)->ZoneType().c_str())) Visit(**It, M, I.Pos);
    // and those another type's assets hold in a pointer array (FoundIn, as ExportGdt reads them; an
    // asset several hold is visited once per holder)
    for (const auto& In : (*It)->FoundIn())
        for (const auto& I : R.Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, In.ZoneType.c_str())) continue;
            const int64_t List = Off(PointerAt(I.Pos + In.Pointers));
            for (int K = 0; List >= 0 && K < In.Count; K++)
                if (const int64_t A = Off(PointerAt(List + 8 * (int64_t)K)); A >= 0) Visit(**It, M, A);
        }
    return true;
}

void ZonekitZone::ExportGdt(const DiskGame::Context& C, DiskGame::Totals& T)
{
    using DiskGame::Kind;
    std::string Error;
    const auto Own = GdtTypes(Error);
    if (Own.empty())
    {
        T.Fail(ZoneName, Kind::Gdt, "", Error);
        return;
    }
    const Gdt::Memory M = GdtMemory();

    auto& Kt = T.Kinds[Kind::Gdt];
    Gdt::Stats S;
    std::vector<std::string> Blocks;
    std::vector<std::pair<const Gdt::Type*, int64_t>> Found;
    for (const auto& Ty : Own)
    {
        // the zone-level assets of its type, those loaded inline in another (Nested), and those
        // another type's assets hold in a pointer array (FoundIn: BO3's attachment uniques in a weapon)
        for (const auto& I : R.Instances)
            if ((I.Parent < 0 || Ty->Nested()) && OwnerIs(I, Ty->ZoneType().c_str())) Found.emplace_back(Ty.get(), I.Pos);
        for (const auto& In : Ty->FoundIn())
            for (const auto& I : R.Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, In.ZoneType.c_str())) continue;
                const int64_t List = Off(PointerAt(I.Pos + In.Pointers));
                for (int K = 0; List >= 0 && K < In.Count; K++)
                    if (const int64_t A = Off(PointerAt(List + 8 * (int64_t)K)); A >= 0) Found.emplace_back(Ty.get(), A);
            }
    }
    std::set<std::pair<std::string, std::string>> Names;   // (type, name): an asset once
    for (size_t N = 0; N < Found.size(); N++)
    {
        const auto& [Ty, Pos] = Found[N];
        const std::string Name = Ty->Name(M, Pos);
        if (!C.Advance(N, Found.size(), Name)) break;
        if (Name.empty())
        {
            Counter("gdt_" + Ty->Id() + "_unnamed")++;
            continue;
        }
        if (Name[0] == ',')
        {
            Kt.References++;   // a name-only header: defined in another zone
            continue;
        }
        if (!C.Wants(Kind::Gdt, Name)) continue;
        if (!Names.emplace(Ty->Id(), ExportNaming::Lower(Name)).second)
        {
            Counter("gdt_" + Ty->Id() + "_twice")++;
            continue;
        }
        std::string Block = Ty->Convert(M, Pos, Name, S);
        if (Block.empty() && S.Files.empty())
        {
            Kt.References++;   // a name-only header: not followed into the zone defining it
            continue;
        }
        Kt.Seen++;
        Counter("gdt_" + Ty->Id())++;
        if (!Block.empty()) Blocks.push_back(std::move(Block));
        // the files the converter writes beside the .gdt, under the gdt folder (never outside it)
        for (const auto& [Path, Bytes] : S.Files)
        {
            const fs::path Rel = fs::path(Path).lexically_normal();
            const bool Inside = !Path.empty() && !Rel.has_root_path() && *Rel.begin() != "..";
            if (Inside && ExportWriters::WriteBytes(fs::path(C.KindDir(Kind::Gdt)) / Rel, reinterpret_cast<const uint8_t*>(Bytes.data()), Bytes.size()))
                Kt.Written++;
            else T.Fail(ZoneName, Kind::Gdt, Path, Inside ? "write failed" : "path outside the gdt folder");
        }
        S.Files.clear();
    }
    C.Advance(Found.size(), Found.size());
    Counter("gdt_entries_filled") += S.Entries;
    Counter("gdt_entries_animations") += S.Animations;
    for (const auto& [E, N] : S.Clamped) Counter("gdt_clamped_" + E) += N;
    for (const auto& [E, N] : S.NotAChoice) Counter("gdt_not_a_choice_" + E) += N;
    for (const auto& [E, N] : S.Counters) Counter("gdt_" + E) += N;
    Counter("gdt_hashes") += S.Hashes;
    Counter("gdt_hashes_named") += S.HashesNamed;
    if (Blocks.empty()) return;
    const std::string Text = Gdt::Document(Blocks);
    const fs::path File = fs::path(C.KindDir(Kind::Gdt)) / (ExportNaming::SafeFileName(ZoneName) + ".gdt");
    if (ExportWriters::WriteBytes(File, reinterpret_cast<const uint8_t*>(Text.data()), Text.size())) Kt.Written += Blocks.size();
    else T.Fail(ZoneName, Kind::Gdt, ZoneName, "write failed");
}

void ZonekitZone::ExportEffects(const DiskGame::Context& C, DiskGame::Totals& T, const char* Type, const EffectReader& Read)
{
    using DiskGame::Kind;
    const bool Materials = C.OnBrings && C.WithImages() && ListsMaterials(), Rest = C.OnBrings && C.Only != nullptr;
    auto& Kt = T.Kinds[Kind::Fx];
    std::vector<int64_t> Found;
    for (const auto& I : R.Instances)
        if (I.Parent < 0 && OwnerIs(I, Type)) Found.push_back(I.Pos);
    const fs::path Dir = C.KindDir(Kind::Fx);
    std::set<std::string> Written;
    for (size_t N = 0; N < Found.size(); N++)
    {
        const std::string Name = AssetName(Kind::Fx, Found[N]);
        if (!C.Advance(N, Found.size(), Name)) break;
        if (IsReference(Kind::Fx, Name, Found[N]))
        {
            Kt.References++;
            continue;
        }
        if (!C.Wants(Kind::Fx, Name) || !Written.insert(ExportNaming::Lower(Name)).second) continue;
        Kt.Seen++;
        std::string Json;
        if (!Read(Found[N], Name, Json))
        {
            T.Fail(ZoneName, Kind::Fx, Name, "elements not read");
            continue;
        }
        const fs::path File = Dir / DiskGame::EffectFile(Name);
        if (ExportWriters::WriteBytes(File, reinterpret_cast<const uint8_t*>(Json.data()), Json.size())) Kt.Written++;
        else T.Fail(ZoneName, Kind::Fx, Name, "write failed");
        if (Materials || Rest)
            DiskGame::EffectRefs(nlohmann::json::parse(Json, nullptr, false), [&](Kind K, const std::string& N) {
                if (K == Kind::Fx && EffectFieldType == nullptr && N.starts_with("vectorfields/")) return;
                if (K == Kind::Material ? Materials : Rest) C.Brings(K, N);
            });
    }
    C.Advance(Found.size(), Found.size());
}

void ZonekitZone::Defines(std::vector<DiskGame::AssetId>& Out) const
{
    std::vector<std::pair<DiskGame::AssetId, int64_t>> At;
    DefinesAt(At);
    Out.reserve(Out.size() + At.size());
    for (auto& [Id, Pos] : At) Out.push_back(std::move(Id));
}

void ZonekitZone::Weighs(std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out) const
{
    std::vector<std::pair<DiskGame::AssetId, int64_t>> At;
    DefinesAt(At);
    // the instance at each position, and the types of the assets listed
    std::unordered_map<int64_t, size_t> InstanceAt;
    for (size_t I = 0; I < R.Instances.size(); I++) InstanceAt.try_emplace(R.Instances[I].Pos, I);
    std::vector<bool> Listed(R.Instances.size()), KindType(R.OwnerNames.size());
    for (const auto& [Id, Pos] : At)
        if (const auto It = InstanceAt.find(Pos); It != InstanceAt.end())
        {
            Listed[It->second] = true;
            KindType[R.Instances[It->second].Owner] = true;
        }
    const auto ReadBytes = [&](const ZoneTables::ZoneResult::Instance& I) {
        uint64_t N = 0;
        for (uint32_t K = I.FirstRead; K < I.EndRead && K < R.Reads.size(); K++) N += (uint64_t)std::llabs(R.Reads[K]);
        return N;
    };
    std::vector<uint64_t> Bytes(R.Instances.size());
    for (size_t I = 0; I < R.Instances.size(); I++)
        if (Listed[I]) Bytes[I] = ReadBytes(R.Instances[I]);
    // an instance of a listed type inside another: its bytes are its own (weighed, or another
    // zone's asset), not the one holding it; taken off the nearest such instance above it, when
    // that one is listed (one deeper is inside the nearer one's already)
    for (size_t J = 0; J < R.Instances.size(); J++)
    {
        const auto& Inner = R.Instances[J];
        if (Inner.Parent < 0 || !KindType[Inner.Owner]) continue;
        int32_t Up = Inner.Parent;
        while (Up >= 0 && !KindType[R.Instances[Up].Owner]) Up = R.Instances[Up].Parent;
        if (Up >= 0 && Listed[Up]) Bytes[Up] -= std::min(Bytes[Up], ReadBytes(Inner));
    }
    Out.reserve(Out.size() + At.size());
    for (auto& [Id, Pos] : At)
    {
        DiskGame::Weight W;
        if (const auto It = InstanceAt.find(Pos); It != InstanceAt.end()) W.Bytes = Bytes[It->second];
        // (a film: its file's size and where its pieces are, not its record's bytes)
        if (Id.K == DiskGame::Kind::Video && Movie) WeighMovie(Pos, W);
        else Weigh(Id.K, Pos, W);
        Out.push_back({ std::move(Id), W });
    }
}

void ZonekitZone::DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
{
    using DiskGame::Kind;
    for (const auto& I : R.Instances)
        for (const auto& [K, Type] : { std::pair<Kind, const char*>{ Kind::Model, ModelType() }, { Kind::Anim, AnimType() } })
        {
            if (!OwnerIs(I, Type)) continue;
            std::string Name = AssetName(K, I.Pos);
            if (!IsReference(K, Name, I.Pos) && !Unwritable(K, I.Pos)) Out.push_back({ { K, std::move(Name) }, I.Pos });
        }
    // the materials it defines, for a game that exports them (each name once)
    std::set<std::string> Materials;
    if (MaterialType)
        for (const auto& I : R.Instances)
        {
            if (!OwnerIs(I, MaterialType)) continue;   // inline in an effect or a model too
            std::string Name = AssetName(Kind::Material, I.Pos);
            if (!Name.empty() && !IsReference(Kind::Material, Name, I.Pos) && Materials.insert(ExportNaming::Lower(Name)).second)
                Out.push_back({ { Kind::Material, std::move(Name) }, I.Pos });
        }
    // the camos it defines, for a game that exports them (each name once)
    std::set<std::string> Camos;
    if (CamoType)
        for (const auto& I : R.Instances)
        {
            if (!OwnerIs(I, CamoType)) continue;
            std::string Name = AssetName(Kind::Camo, I.Pos);
            if (!Name.empty() && !IsReference(Kind::Camo, Name, I.Pos) && Camos.insert(ExportNaming::Lower(Name)).second)
                Out.push_back({ { Kind::Camo, std::move(Name) }, I.Pos });
        }
    // the effects its fx kind writes (each name once), and what it writes beside them
    std::set<std::string> Effects;
    for (const char* Type : { EffectType, EffectFieldType })
        if (Type)
            for (const auto& I : R.Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, Type)) continue;
                std::string Name = Type == EffectType ? AssetName(Kind::Fx, I.Pos) : StringAt(PointerAt(I.Pos));
                if (!Name.empty() && !(Type == EffectType ? IsReference(Kind::Fx, Name, I.Pos) : Name[0] == ',') &&
                    Effects.insert(ExportNaming::Lower(Name)).second)
                    Out.push_back({ { Kind::Fx, std::move(Name) }, I.Pos });
            }
    // its films, for a game that exports them (each name once)
    std::set<std::string> Movies;
    if (MovieType)
        for (const auto& I : R.Instances)
        {
            if (!OwnerIs(I, MovieType)) continue;
            std::string Name = AssetName(Kind::Video, I.Pos);
            if (!Name.empty() && !IsReference(Kind::Video, Name, I.Pos) && Movies.insert(ExportNaming::Lower(Name)).second)
                Out.push_back({ { Kind::Video, std::move(Name) }, I.Pos });
        }
}

std::string ZonekitZone::IndexKey() const
{
    // an index made before the zones listed their materials is made again (one made before their
    // camos or films is not: those are kept beside it, ZoneIndex's side kinds)
    // (a zone not opened, asked for the key alone: its profile)
    std::string Error;
    const auto* Of = Loaded != nullptr ? Loaded : ExportWriters::ZoneProfile(ProfileUsed(), Error);
    return (Of != nullptr ? ProfileKey(*Of) : Error) + (MaterialType ? "+materials2" : "");
}

void ZonekitZone::ExportMaterialImages(std::set<std::string> Images, const DiskGame::Context& C, DiskGame::Totals& T)
{
    for (auto It = Images.begin(); It != Images.end();)
        It = It->empty() || (*It)[0] == '$' ? Images.erase(It) : std::next(It);
    if (!Images.empty() && ExporterOf(DiskGame::Kind::Image) != nullptr) ExportTextures(Images, C, T);
}

void ZonekitZone::ExportsMaterials(const char* Type, MaterialReader Read, bool Indexed)
{
    if (Indexed) MaterialType = Type;
    Exports(DiskGame::Kind::Material, [this, Type, Read = std::move(Read)](const DiskGame::Context& C, DiskGame::Totals& T) {
        using DiskGame::Kind;
        auto& Kt = T.Kinds[Kind::Material];
        std::vector<std::pair<int64_t, std::string>> Found;
        std::set<std::string> Seen, ReferencedHere;
        for (const auto& I : R.Instances)
        {
            if (!OwnerIs(I, Type)) continue;   // inline in an effect or a model too
            std::string Name = AssetName(Kind::Material, I.Pos);
            if (IsReference(Kind::Material, Name, I.Pos))
            {
                Name = Referenced(Kind::Material, Name);
                if (!Name.empty() && C.Wants(Kind::Material, Name)) ReferencedHere.insert(Name);
                continue;
            }
            if (Name.empty() || !C.Wants(Kind::Material, Name) || !Seen.insert(ExportNaming::Lower(Name)).second) continue;
            Found.emplace_back(I.Pos, std::move(Name));
        }
        for (const auto& N : ReferencedHere)
            if (!Seen.count(ExportNaming::Lower(N)))
            {
                Kt.References++;
                C.Needs(Kind::Material, N);
            }
        const fs::path Dir = C.KindDir(Kind::Material);
        std::set<std::string> Images;
        for (size_t N = 0; N < Found.size(); N++)
        {
            const auto& [Pos, Name] = Found[N];
            if (!C.Advance(N, Found.size(), Name)) break;
            Kt.Seen++;
            std::string Json;
            if (!Read(Name, Live().Addr((uint64_t)Pos), Json, Images))
            {
                T.Fail(ZoneName, Kind::Material, Name, "not read");
                continue;
            }
            // ei/gfx_fire: its folders kept, each part a safe file name
            fs::path File = Dir;
            std::string Part;
            for (char Ch : Name + "/")
                if (Ch == '/' || Ch == '\\')
                {
                    if (!Part.empty() && Part != "." && Part != "..") File /= ExportNaming::SafeFileName(Part);
                    Part.clear();
                }
                else Part += Ch;
            File += ".json";
            if (ExportWriters::WriteBytes(File, reinterpret_cast<const uint8_t*>(Json.data()), Json.size())) Kt.Written++;
            else T.Fail(ZoneName, Kind::Material, Name, "write failed");
        }
        C.Advance(Found.size(), Found.size());
        // their images, as a model's textures: this zone's, the others needed from where they are
        ExportMaterialImages(std::move(Images), C, T);
    });
}

bool WalkWithProfile(const std::string& FastFilePath, ByteView Zone, ProfileWalk& Out,
                     std::string& Error)
{
    Out = ProfileWalk();
    const DiskGame::IDiskGame* Game = DiskGame::Detect(FastFilePath);
    const auto Unopened = Game ? Game->Unopened() : nullptr;
    const auto* Zk = dynamic_cast<const ZonekitZone*>(Unopened.get());
    if (Zk == nullptr)
    {
        Error = Game ? std::string(Game->Id()) + " is not read by zonekit tables" : "no game reads this fast file";
        return false;
    }
    const ExportWriters::LoadedProfile* Loaded = ExportWriters::ZoneProfile(Zk->ProfileUsed(), Error);
    return Loaded != nullptr && wolff::ZoneTables::WalkWithProfile(*Loaded, Zone, Out, Error);
}

uint64_t ZonekitZone::Footprint() const
{
    // the zone, its served copy and the walk
    return Bytes.size() * 2 + R.Instances.size() * sizeof(ZoneTables::ZoneResult::Instance) + R.Reads.size() * 16 +
           (R.Links.size() + R.BackRefs.size()) * 16;
}
