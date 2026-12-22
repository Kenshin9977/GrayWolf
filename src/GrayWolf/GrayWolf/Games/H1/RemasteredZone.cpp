#include "stdafx.h"

#include "Games/H1/RemasteredZone.h"

#include "CoDPackageCache.h"
#include "DiskGameSizes.h"
#include "ExportWriters.h"
#include "GameModernWarfareRM.h"
#include "Games/IW/IwEffects.h"
#include "Games/IW/IwWeaponDefs.h"
#include "Games/Treyarch/TreyarchPackages.h"
#include "ICoDGame.h"
#include "MapLive.h"
#include "PAKSupport.h"

#include <format>
#include <set>
#include <unordered_set>

namespace
{
    // GfxImage (0x68, both titles): format at 0x18, streamed flag at 0x35, name at 0x60. A loaded
    // image keeps its pixels in the zone (0x38), their size at 0x24 and its size at 0x2c/0x2e; a
    // streamed one its levels' sizes at 0x40 (MWRGfxImage) and its pixels in imagefile<N>.pak.
    constexpr int64_t ImageFormatAt = 0x18, ImageDataSizeAt = 0x24, ImageWidthAt = 0x2c, ImageHeightAt = 0x2e;
    constexpr int64_t ImageStreamedAt = 0x35, ImageDataAt = 0x38, ImageNameAt = 0x60;
    // XModel's bone count
    constexpr int64_t ModelBoneCountAt = 8;
}

RemasteredZone::RemasteredZone(const Title& Game, const std::string& Path, std::string BookDir,
                               std::function<std::vector<std::filesystem::path>()> BookZones, Install Where)
    : IWZone(Path), G(Game), Packages(std::move(Where)), Books(Game.Materials, std::move(BookDir), std::move(BookZones))
{
    using namespace DiskGame;
    Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
    Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
    Exports(Kind::Map, [this](const Context& C, Totals& T) {
        LoadMeshes([](int64_t) { return true; });
        ExportMap(C, T);
    });
    ExportsScriptFiles(G.ScriptVm);
    ExportsIwRawfiles();
    ExportsIwStringTables();
    ExportsIwWeapons(*G.Weapons);
    ExportsIwEffects(*G.Effects, G.ReadMaterial, G.TechsetAt);
    if (const Exporter* Models = ExporterOf(Kind::Model))
        Exports(Kind::Model, [this, Base = *Models](const Context& C, Totals& T) {
            // (asked as ExportLive asks, in its order: --limit counts the names)
            LoadMeshes([&](int64_t Pos) {
                const std::string Model = AssetName(Kind::Model, Pos);
                const bool Named = Unwritable(Kind::Model, Pos) == nullptr && IsReference(Kind::Model, Model, Pos);
                return C.Wants(Kind::Model, Named ? Referenced(Kind::Model, Model) : Model);
            });
            Base(C, T);
            if (G.CompositeCount >= 0) ExportComposites(C, T);
        });
}

void RemasteredZone::LoadMeshes(const std::function<bool(int64_t Model)>& Wanted)
{
    if (!G.MeshesElsewhere) return;
    std::unordered_set<int64_t> Models;
    for (const auto& I : Walk().Instances)
    {
        if (!OwnerIs(I, "xmodel") || !Wanted(I.Pos)) continue;
        Models.insert(I.Pos);
        if (!IsComposite(I.Pos)) continue;
        const int64_t List = Off(PointerAt(I.Pos + G.CompositeList));
        for (int64_t N = 0; List >= 0 && N < At<uint8_t>(Zone(), I.Pos + G.CompositeCount); N++) Models.insert(Off(PointerAt(List + N * 8)));
    }
    LoadMeshesBeside(G.Lods, [&](int64_t Pos) { return Models.count(Pos) != 0; });
}

void RemasteredZone::ExportComposites(const DiskGame::Context& C, DiskGame::Totals& T)
{
    using DiskGame::Kind;
    const auto& Img = Image();
    std::unordered_set<int64_t> Images;
    for (const auto& I : Walk().Instances)
        if (OwnerIs(I, ImageType())) Images.insert(I.Pos);
    // the merged models' textures, written by the image kind: an image held here, renamed as the
    // image export names it
    std::set<std::string> TextureNames;
    ExportWriters::ModelTextures Tex = Textures(C);
    if (ExporterOf(Kind::Image) != nullptr)
        Tex.Take = [&](XImage_t& X) {
            if (X.ImagePtr == 0 || X.ImageName.empty()) return false;
            if (X.ImagePtr != ExportWriters::ImageElsewhere && !Images.count((int64_t)(X.ImagePtr - Live().Origin()))) return false;
            X.ImageName = Referenced(Kind::Image, X.ImageName);
            TextureNames.insert(X.ImageName);
            X.ImageName = ExportNaming::SafeFileName(X.ImageName);
            return true;
        };
    for (const auto& I : Walk().Instances)
    {
        if (!OwnerIs(I, "xmodel") || !IsComposite(I.Pos)) continue;
        const std::string Model = AssetName(Kind::Model, I.Pos);
        if (ZonekitZone::IsReference(Kind::Model, Model, I.Pos) || !C.Wants(Kind::Model, Model)) continue;
        const int64_t List = Off(At<uint64_t>(Img, I.Pos + G.CompositeList));
        const uint8_t Count = At<uint8_t>(Img, I.Pos + G.CompositeCount);
        std::string Json = "{\n\t\"model\": \"" + Model + "\",\n\t\"parts\": [";
        std::vector<CoDModel_t> Parts;
        for (uint8_t N = 0; List >= 0 && N < Count; N++)
        {
            const int64_t Part = Off(At<uint64_t>(Img, List + 8 * (int64_t)N));
            std::string PartName = Part >= 0 ? AssetName(Kind::Model, Part) : std::string();
            const bool Here = Part >= 0 && !IsReference(Kind::Model, PartName, Part) && Unwritable(Kind::Model, Part) == nullptr;
            if (Part >= 0 && !Here) PartName = Referenced(Kind::Model, PartName);
            Json += std::string(N ? "," : "") + "\n\t\t{ \"model\": \"" + PartName + "\" }";
            if (!Here)
            {
                Counter("models_composite_parts_elsewhere")++;
                if (!PartName.empty()) C.Needs(Kind::Model, PartName);
                continue;
            }
            CoDModel_t M;
            M.AssetName = ExportNaming::SafeFileName(PartName);
            M.AssetPointer = Live().Addr((uint64_t)Part);
            Parts.push_back(M);
        }
        Json += "\n\t]\n}\n";
        const std::filesystem::path File = std::filesystem::path(C.KindDir(Kind::Model)) / ExportNaming::SafeFileName(Model) /
                                           (ExportNaming::SafeFileName(Model) + ".parts.json");
        if (ExportWriters::WriteBytes(File, (const uint8_t*)Json.data(), Json.size())) Counter("models_composite_parts_written")++;
        else T.Fail(Name(), Kind::Model, Model, "parts write failed");
        if (Parts.empty()) continue;
        // the parts in place (bones joined by name), as WWII's composites
        size_t Read = 0;
        std::string Crash;
        const int Code = ExportWriters::ExportComposite(ExportNaming::SafeFileName(Model), Parts, File.parent_path().string(), Tex, Read, Crash);
        if (Code == static_cast<int>(ExportGameResult::Success)) Counter("models_composite_written")++, Counter("models_composite_parts_merged") += Read;
        else T.Fail(Name(), Kind::Model, Model, "composite code " + std::to_string(Code) + (Crash.empty() ? "" : " " + Crash));
    }
    if (!TextureNames.empty()) ExportTextures(TextureNames, C, T);
}

const ICoDGame& RemasteredZone::LiveGame() const
{
    return LiveGames::Get(G.Live);
}

void RemasteredZone::DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
{
    // with the images
    ZonekitZone::DefinesAt(Out);
    DefineStreamed(Out, ImageNameAt, Loaded);
}

void RemasteredZone::Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const
{
    // a streamed image: its largest level (a resident one is its bytes in the zone)
    if (K == DiskGame::Kind::Image && Streams.count(Pos) && Pos + (int64_t)sizeof(MWRGfxImage) <= (int64_t)Image().size())
        W = DiskGame::Sizes::PakImageWeight(At<MWRGfxImage>(Image(), Pos));
}

bool RemasteredZone::IsReference(DiskGame::Kind K, const std::string& Name, int64_t Pos) const
{
    if (ZonekitZone::IsReference(K, Name, Pos)) return true;
    return K == DiskGame::Kind::Model && At<uint8_t>(Zone(), Pos + G.Lods.LodCount) == 0 && At<uint8_t>(Zone(), Pos + ModelBoneCountAt) == 0 &&
           !IsComposite(Pos);
}

IwZoneAnimOwners::ZoneView RemasteredZone::OwnerView() const
{
    return { &Image(), &Walk(), [this](uint64_t A) { return Off(A); }, [this](int64_t F) { return TextAt(F); },
             [this](const std::string& T, int64_t P) { return NamedAsset(T, P); },
             [this](int64_t P, std::string& N, std::vector<uint8_t>& B) {
                 N = AssetName(DiskGame::Kind::Rawfile, P);
                 return RawBytes(P, { 0xc, 0x10, 8 }, B);
             },
             [this](uint64_t A, uint64_t N, std::vector<uint8_t>& B) { return BytesAt(A, N, B); }, &Slots };
}

std::unique_ptr<XImageDDS> RemasteredZone::DiskImage(const XImage_t& Image)
{
    RemasteredZone* Current = ServedZone<RemasteredZone>();
    if (Current == nullptr) return nullptr;
    return Current->DecodeAt((int64_t)(Image.ImagePtr - VirtualGameSession::Base), Image.ImageUsage);
}

bool RemasteredZone::HasPixels(int64_t Pos) const
{
    return Off(PointerAt(Pos + ImageDataAt)) >= 0 && At<uint32_t>(Image(), Pos + ImageDataSizeAt) != 0
        && At<uint16_t>(Image(), Pos + ImageWidthAt) != 0 && At<uint16_t>(Image(), Pos + ImageHeightAt) != 0;
}

std::unique_ptr<uint8_t[]> RemasteredZone::PakPixels(unsigned Pak, uint64_t Start, uint64_t Size, uint32_t& Out) const
{
    Out = 0;
    const std::string Name = std::format("imagefile{}.pak", Pak);
    if (Packages.Storage == nullptr) return PAKSupport::AWExtractImagePackage((std::filesystem::path(Packages.Root) / Name).string(), Start, Size, Out);
    if (Packages.Storage->GetFileSystem() == nullptr || !Packages.Storage->GetFileSystem()->Exists(Name)) return nullptr;
    size_t Got = 0;
    auto Pixels = Packages.Storage->ExtractPackageObject(Name, Start, Size, Got);
    Out = (uint32_t)Got;
    return Pixels;
}

std::unique_ptr<XImageDDS> RemasteredZone::DecodeAt(int64_t Pos, ImageUsageType Usage)
{
    if (Pos < 0 || Pos + ImageNameAt + 8 > (int64_t)Image().size()) return nullptr;
    const auto Info = CoDAssets::GameInstance->Read<MWRGfxImage>(VirtualGameSession::Address((uint64_t)Pos));
    if (const auto It = Streams.find(Pos); It != Streams.end())
    {
        uint32_t Width = 0, Height = 0;
        const PakEntry& E = It->second[GameReaders::LargestLevel(Info, Width, Height)];
        if (E.End <= E.Start) return nullptr;
        uint32_t Size = 0;
        auto Pixels = PakPixels((unsigned)PakOf(E), E.Start, E.End - E.Start, Size);
        return GameReaders::TranslatePakImage(std::move(Pixels), Size, Info.ImageFormat, Info.MapType, Width, Height, Usage);
    }
    if (!HasPixels(Pos)) return nullptr;
    const int64_t Data = Off(PointerAt(Pos + ImageDataAt));
    const uint32_t Size = At<uint32_t>(Image(), Pos + ImageDataSizeAt);
    if (Data + (int64_t)Size > (int64_t)Image().size()) return nullptr;
    auto Pixels = std::make_unique<uint8_t[]>(Size);
    std::memcpy(Pixels.get(), Image().data() + Data, Size);
    return GameReaders::TranslatePakImage(std::move(Pixels), Size, Info.ImageFormat, Info.MapType, At<uint16_t>(Image(), Pos + ImageWidthAt),
                                             At<uint16_t>(Image(), Pos + ImageHeightAt), Usage);
}

void RemasteredZone::Served(bool On)
{
    DetailsServed.reset();
    ImagesServed.reset();
    if (!On) return;
    MeshZones.Serve();
    ImagesServed.emplace(G.ImagesElsewhere(), [this](const std::string& Header, std::vector<std::pair<uint32_t, std::string>>& Out) {
        return Books.Find(!Header.empty() && Header[0] == ',' ? Header.substr(1) : Header, Out);
    });
    DetailsServed.emplace(IwMaterial::Elsewhere, [this](const std::string& Name, IwMaterial::Details& Out) { return Books.Whole(Name, Out); });
}

void RemasteredZone::Fixups()
{
    Served(true);   // opened: the zone the handlers reach
    Slots = HeaderScriptStrings();
    const auto& Z = Zone();
    LinkLodSurfaces(G.Lods);
    ReadStreams(ImageStreamedAt);
    for (const auto& I : Walk().Instances)
        if (OwnerIs(I, "image") && At<uint8_t>(Z, I.Pos + ImageStreamedAt) == 0 && HasPixels(I.Pos)) Loaded.push_back(I.Pos);
    Counter("images_loaded") += Loaded.size();
}

std::unique_ptr<XImageDDS> RemasteredZone::Decode(int64_t Pos)
{
    const auto Usage = At<uint8_t>(Zone(), Pos + ImageFormatAt) == 84 ? ImageUsageType::NormalMap : ImageUsageType::DiffuseMap;
    return DecodeAt(Pos, Usage);
}

void RemasteredZone::ExportImages(const DiskGame::Context& C, DiskGame::Totals& T)
{
    ImageList L;
    // the streamed ones in pak order, then the loaded ones in zone order
    L.Order = StreamOrder();
    L.Order.insert(L.Order.end(), Loaded.begin(), Loaded.end());
    L.NameAt = ImageNameAt;
    // what the output file is made of: the four pak entries (or the zone's pixels), the format
    // and the extension
    L.KeyOf = [this](int64_t Pos, const std::string& Extension) {
        ExportWriters::ContentKey Key;
        if (Streams.count(Pos))
            MixStreams(Pos, Key);
        else
        {
            const int64_t Data = Off(PointerAt(Pos + ImageDataAt));
            const uint32_t Size = At<uint32_t>(Image(), Pos + ImageDataSizeAt);
            for (uint32_t K = 0; Data >= 0 && K < Size && Data + K < (int64_t)Image().size(); K++) Key.Mix(Image()[(size_t)(Data + K)]);
            Key.Mix(At<uint32_t>(Image(), Pos + ImageWidthAt));
        }
        return Key.Mix(At<uint8_t>(Zone(), Pos + ImageFormatAt)).Mix(Extension).Key();
    };
    L.Decode = [this](int64_t Pos, const std::string&) { return Decode(Pos); };
    ExportImageList(C, T, L);
}

void RemasteredZone::ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T)
{
    // loaded sounds are in the zone, streamed and primed ones FLAC in soundfile<N>.pak
    // (french/fra_soundfile<N>.pak when localized); an empty file is a failure
    ExportPakSounds(C, T, Packages.Root, true, G.Aliases,
                    [Size = G.AliasEntrySize](uint64_t Address, const std::string& Name, std::set<uint64_t>& Unique, std::vector<CoDAsset_t*>& Found) {
                        GameModernWarfareRM::AddAliasSounds(CoDAssets::GameInstance->Read<MWRSoundAlias>(Address), Name, Unique, Found, Size);
                    },
                    Packages.Storage);
}

bool RemasteredZone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
{
    if (!ReadLevel(Scene, Models, G.Level, G.ReadMaterial)) return false;
    // (Modern Warfare Remastered keeps its levels' visions in a common zone)
    const bool Multiplayer = std::filesystem::path(FastFilePath()).filename().string().starts_with("mp_");
    ReadLook(Scene, Multiplayer ? std::vector<std::string>{ "patch_common_mp.ff", "common_mp.ff" } : std::vector<std::string>{ "patch_common.ff", "common.ff" });
    return true;
}

bool RemasteredZone::PullBeside(const std::string& File)
{
    if (Packages.Storage == nullptr) return false;
    std::string Error;
    return !TreyarchPackages::ExtractFastFiles(Packages.Storage.get(), File, std::filesystem::path(FastFilePath()).parent_path().string(), Error, ".fd").empty();
}
