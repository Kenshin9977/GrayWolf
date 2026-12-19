#include "stdafx.h"

#include "Bo4DiskExport.h"
#include "NameDbUpdater.h"
#include "Bo4SoundBanks.h"
#include "DiskGame.h"
#include "ICoDGame.h"
#include "VirtualGameSession.h"
#include "ExportNaming.h"
#include "ExportWriters.h"

#include "CoDAssets.h"
#include "CoDPackageCache.h"
#include "CoDAssetType.h"
#include "CoDRawImageTranslator.h"
#include "DBGameAssets.h"
#include "GameBlackOps4.h"
#include "T8StringDecrypt.h"
#include "SettingsManager.h"
#include "Strings.h"
#include "FastFile.h"
#include "FileSystems.h"
#include "Image.h"
#include "WraithNameIndex.h"
#include "ZoneTableWalker.h"
#include "ZonekitZone.h"
#include "Games/Treyarch/TreyarchPackages.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

namespace fs = std::filesystem;

namespace Bo4DiskExport
{
namespace
{
    // Image names: the fnv1a index shipped in package_index (the Dev build has none of its
    // own, so the Release one next to it is tried too).
    const WraithNameIndex& ImageNames()
    {
        static std::once_flag Once;
        static WraithNameIndex Index;
        std::call_once(Once, []() {
            const fs::path App(FileSystems::GetApplicationPath());
            for (const fs::path& Dir : {App / "package_index", App.parent_path() / "Release" / "package_index"})
                if (fs::exists(Dir / "fnv1a_ximages.wni"))
                {
                    Index.LoadIndex((Dir / NameDbUpdater::HashSlingerTreyarch).string());
                    Index.LoadIndex((Dir / "fnv1a_ximages.wni").string());
                    break;
                }
        });
        return Index;
    }

    // The zone's own string list, for GameStringHandler during a model export (bone names): the
    // bone ids index it. An encrypted one ([id & 0xC0 == 0x80][length][ciphertext]) is what the
    // game's interning (0x2756910) decrypts with 0x3c4c570 - the live cipher, DecryptString.
    // per thread: bo4-disk-export reads several zones at once
    thread_local std::vector<std::string> ZoneStrings;
    thread_local const std::vector<std::string>* BesideStrings = nullptr;   // ServeBesideStrings'

    std::string DiskStringEntry(uint64_t Index)
    {
        if (Index & BesideString) return VirtualGameSession::SlotString(BesideStrings, Index & ~(uint64_t)BesideString);
        return VirtualGameSession::SlotString(&ZoneStrings, Index);
    }

    void ReadZoneStrings(ByteView Zone);
}

// the zone's string table, decrypted as the game does - for diagnosis (bo4-disk-export --strings)
const std::vector<std::string>& ZoneStringTable(ByteView Zone)
{
    ReadZoneStrings(Zone);
    return ZoneStrings;
}

std::string ZoneString(ByteView Zone, size_t Start, size_t& End)
{
    End = std::find(Zone.begin() + (ptrdiff_t)Start, Zone.end(), 0) - Zone.begin();
    const uint8_t* S = Zone.data() + Start;
    const size_t Len = End - Start;
    if (Len >= 1 && (S[0] & 0xC0) == 0x80)
    {
        // the newer ciphers, [id][text] up to the NUL (T8StringDecrypt; the DLC zombies maps use them)
        if (T8StringDecrypt::NulTerminated(S[0]))
        {
            std::vector<char> Copy(S, S + Len + 1);
            const char* Text = T8StringDecrypt::DecryptString(Copy.data());
            return std::string(Text, strnlen(Text, Copy.size() - (size_t)(Text - Copy.data())));
        }
        if (Len < 2) return std::string();
        // DecryptString works over the declared length (S[1]), which the bytes up to the NUL
        // may not reach: pad the copy to it
        std::vector<uint8_t> Copy(S + 2, S + Len);
        Copy.resize(std::max<size_t>(Copy.size(), S[1]) + 1, 0);
        return GameBlackOps4::DecryptString(Copy.data(), S[1], S[0], 0);
    }
    return std::string(reinterpret_cast<const char*>(S), Len);
}

namespace
{
    void ReadZoneStrings(ByteView Zone)
    {
        ZoneStrings.clear();
        if (Zone.size() < 0x20) return;
        int32_t Count = 0;
        uint64_t Ptr = 0;
        std::memcpy(&Count, Zone.data(), 4);
        std::memcpy(&Ptr, Zone.data() + 8, 8);
        if (Ptr == 0 || Count <= 0) return;
        size_t Pos = 0x20 + 8 * (size_t)Count;
        for (int32_t K = 0; K < Count && Pos < Zone.size(); K++)
        {
            uint64_t Slot = 0;
            std::memcpy(&Slot, Zone.data() + 0x20 + 8 * (size_t)K, 8);
            if (Slot != 0xFFFFFFFFFFFFFFFFull) { ZoneStrings.emplace_back(); continue; }
            size_t End = 0;
            ZoneStrings.push_back(ZoneString(Zone, Pos, End));
            Pos = End + 1;
        }
    }

    using ExportNaming::At;
    using ExportNaming::Lower;
    using ExportNaming::SafeFileName;

    // What an image's output file is made of: the streamed payload's package key (the key names
    // the bytes) or a hash of the in-zone bytes, plus every field that shapes the file and the
    // extension. 0 when the image has no pixels to write.
    uint64_t ContentKey(ByteView Zone, const ImageInfo& Img, const std::string& Ext)
    {
        uint64_t H = 0x9E3779B97F4A7C15ull;
        auto Mix = [&H](const void* P, size_t N) {
            const uint8_t* B = static_cast<const uint8_t*>(P);
            size_t I = 0;
            for (; I + 8 <= N; I += 8)
            {
                uint64_t W;
                std::memcpy(&W, B + I, 8);
                H = (H ^ W) * 0xFF51AFD7ED558CCDull;
                H ^= H >> 32;
            }
            for (; I < N; I++) H = (H ^ B[I]) * 0x100000001B3ull;
        };
        if (!Img.Streamed && Img.PayloadPos >= 0)
        {
            if (Img.PayloadPos + (int64_t)Img.PayloadSize > (int64_t)Zone.size()) return 0;
            Mix(Zone.data() + Img.PayloadPos, Img.PayloadSize);
            Mix(&Img.Width, 2); Mix(&Img.Height, 2); Mix(&Img.Depth, 2); Mix(&Img.Mips, 1);
        }
        else if (Img.MipHash != 0 && Img.MipSize != 0)
        {
            Mix(&Img.MipHash, 8); Mix(&Img.MipSize, 4); Mix(&Img.MipWidth, 2); Mix(&Img.MipHeight, 2);
        }
        else
            return 0;
        Mix(&Img.Format, 4); Mix(&Img.MapType, 1); Mix(Ext.data(), Ext.size());
        return H ? H : 1;
    }

}

bool ReadZone(ByteView Zone, const std::string& Profile, ZoneAssets& Out,
              std::string& Error)
{
    const ExportWriters::LoadedProfile* L = ExportWriters::ZoneProfile(Profile, Error);
    if (L == nullptr) return false;
    const ZoneTables::ZoneResult R = ZoneTables::WalkZone(Zone, L->Tables, L->Profile.TypeNames,
                                                      L->Profile.Rules, true);
    if (R.ParseFailed)
    {
        Error = R.Why;
        return false;
    }
    // every pointer resolved the way the disk template does (ResolveLinks, ZonekitZone.h)
    const ResolvedLinks Links = ResolveLinks(R, L->Profile.Rules, true, Zone);
    Out.Links = Links.Links;
    Out.BackRefs = R.BackRefs.size();
    for (const char* K : {"links_asset", "links_data"})
        if (auto It = Links.Counters.find(K); It != Links.Counters.end()) Out.BackRefsResolved += It->second;
    DescribeZone(Zone, R, Out);
    return true;
}

void DescribeZone(ByteView Zone, const ZoneTables::ZoneResult& R, ZoneAssets& Out)
{
    Out.Why = R.Why;
    Out.Complete = R.Why == "walked to the end";
    const WraithNameIndex& Names = ImageNames();
    for (const auto& I : R.Instances)
    {
        const std::string& Type = R.OwnerNames[I.Owner];
        if (I.Parent < 0) Out.Assets.emplace_back(Type, I.Pos);
        Out.Roots.emplace_back(Type, I.Pos);
        if (Type == "xmodel" && I.EndRead > I.FirstRead)
            Out.Models.emplace_back(At<uint64_t>(Zone, I.Pos) & 0xFFFFFFFFFFFFFFFull, I.Pos);
        if (Type == "material" && I.EndRead > I.FirstRead)
            Out.Materials.emplace_back(At<uint64_t>(Zone, I.Pos) & 0xFFFFFFFFFFFFFFFull, I.Pos);
        if (Type == "xanim" && I.EndRead > I.FirstRead)
            Out.Anims.emplace_back(At<uint64_t>(Zone, I.Pos + offsetof(BO4XAnim, NamePtr)) & 0xFFFFFFFFFFFFFFFull,
                                   I.Pos);
        if (Type != "image" || I.EndRead <= I.FirstRead) continue;
        ImageInfo Img;
        Img.Pos = I.Pos;
        Img.Hash = At<uint64_t>(Zone, I.Pos + 0x20) & 0xFFFFFFFFFFFFFFFull;
        const auto Found = Names.NameDatabase.find(Img.Hash);
        char Fallback[32] = {};
        snprintf(Fallback, sizeof(Fallback), "ximage_%llx", (unsigned long long)Img.Hash);
        Img.Name = Found != Names.NameDatabase.end() ? Found->second : Fallback;
        Img.PayloadSize = At<uint32_t>(Zone, I.Pos + 0x60);
        Img.Format = At<uint32_t>(Zone, I.Pos + 0x64);
        Img.Width = At<uint16_t>(Zone, I.Pos + 0x68);
        Img.Height = At<uint16_t>(Zone, I.Pos + 0x6a);
        Img.Depth = At<uint16_t>(Zone, I.Pos + 0x6c);
        Img.Semantic = At<uint8_t>(Zone, I.Pos + 0x78);
        Img.MapType = At<uint8_t>(Zone, I.Pos + 0x79);
        Img.Mips = At<uint8_t>(Zone, I.Pos + 0x7a);
        Img.Streamed = At<uint8_t>(Zone, I.Pos + 0x7c) != 0;
        // the payload is the image's own read of u32@0x60 bytes (its SELF read is the first)
        if (!Img.Streamed && Img.PayloadSize != 0)
            for (uint32_t K = I.FirstRead + 1; K < I.EndRead; K++)
                if (R.Owners[K] == I.Owner && R.Reads[K] == (int64_t)Img.PayloadSize)
                {
                    Img.PayloadPos = R.ReadPos[K];
                    break;
                }
        // the mip records: the last read of u8@0x7d x 0x28 bytes (the table's BYTES+ at +0x30)
        const uint8_t MipCount = At<uint8_t>(Zone, I.Pos + 0x7d);
        int64_t MipPos = -1;
        for (uint32_t K = I.FirstRead + 1; MipCount && K < I.EndRead; K++)
            if (R.Owners[K] == I.Owner && R.Reads[K] == (int64_t)MipCount * 0x28) MipPos = R.ReadPos[K];
        // as GameBlackOps4::LoadXImage: the widest mip, its size the delta of the running sizes
        uint32_t Prev = 0;
        for (uint8_t M = 0; MipPos >= 0 && M < MipCount; M++)
        {
            const int64_t P = MipPos + (int64_t)M * 0x28;
            Img.MipKeys.push_back(At<uint64_t>(Zone, P));
            const uint32_t Size = At<uint32_t>(Zone, P + 0x20);
            const uint16_t W = At<uint16_t>(Zone, P + 0x24);
            if (W > Img.MipWidth)
            {
                Img.MipWidth = W;
                Img.MipHeight = At<uint16_t>(Zone, P + 0x26);
                Img.MipHash = At<uint64_t>(Zone, P);
                Img.MipSize = M == 0 ? Size >> 4 : (Size >> 4) - (Prev >> 4);
            }
            Prev = Size;
        }
        Out.Images.push_back(std::move(Img));
    }
}

bool LoadZone(const std::string& Path, ZoneBytes& Zone, std::string& Error)
{
    // a .ff with its update patch beside it: the patched zone (Wolff decodes the .fd over the .ff)
    if (Lower(fs::path(Path).extension().string()) == ".ff")
        return FastFile::DecompressLatest(Path, Zone, Error);
    std::ifstream In(Path, std::ios::binary | std::ios::ate);
    if (!In)
    {
        Error = "cannot open " + Path;
        return false;
    }
    const std::streamsize Size = In.tellg();
    In.seekg(0);
    Zone.resize(static_cast<size_t>(Size));
    if (!In.read(reinterpret_cast<char*>(Zone.data()), Size))
    {
        Error = "cannot read " + Path;
        return false;
    }
    return true;
}

bool Zones(const std::string& Input, CoDPackageCache* Packages, const std::string& CacheDir,
           const std::string& UiRes, std::vector<std::string>& Out, size_t& Skipped, std::string& Error)
{
    if (Input.rfind("casc:", 0) == 0)
    {
        if (Packages == nullptr)
        {
            Error = "casc: zones need --install";
            return false;
        }
        Out = TreyarchPackages::ExtractFastFiles(Packages, Input.substr(5), CacheDir, Error);
        if (Out.empty())
        {
            Error = "no fast file matches " + Input + " " + Error;
            return false;
        }
    }
    else if (fs::is_directory(Input))
    {
        for (const auto& E : fs::directory_iterator(Input))
        {
            const std::string Ext = E.path().extension().string();
            if (Ext == ".ff" || Ext == ".bin") Out.push_back(E.path().string());
        }
    }
    else if (fs::path(Input).extension() == ".txt")
    {
        // a list: one zone, folder or casc:<pattern> per line, each read as its own input (a casc:
        // line pulled from the packages, as on the command line)
        std::ifstream F(Input);
        std::string Line;
        while (std::getline(F, Line))
        {
            while (!Line.empty() && (Line.back() == '\r' || Line.back() == ' ')) Line.pop_back();
            if (Line.empty()) continue;
            if (Lower(fs::path(Line).extension().string()) == ".txt")
            {
                Error = "a list inside a list: " + Line;
                return false;
            }
            std::vector<std::string> One;
            size_t SkippedOne = 0;
            std::string LineError;
            if (!Zones(Line, Packages, CacheDir, "all", One, SkippedOne, LineError))
            {
                Error = Line + ": " + LineError;
                return false;
            }
            Out.insert(Out.end(), One.begin(), One.end());
        }
    }
    else
        Out.push_back(Input);
    const size_t Listed = Out.size();
    Out.erase(std::remove_if(Out.begin(), Out.end(), [&](const std::string& Z) { return !KeepZoneForUiRes(Z, UiRes); }),
              Out.end());
    Skipped = Listed - Out.size();
    if (Out.empty() && Error.empty()) Error = "no zone in " + Input;
    return !Out.empty();
}

bool KeepZoneForUiRes(const std::string& Zone, const std::string& UiRes)
{
    const std::string Res = Lower(UiRes);
    if (Res.empty() || Res == "all") return true;
    // the resolution tag is the first token, or the second after a locale prefix
    const std::string Stem = Lower(fs::path(Zone).stem().string());
    const size_t A = Stem.find('_');
    const std::string T0 = Stem.substr(0, A);
    const std::string T1 = A == std::string::npos ? "" : Stem.substr(A + 1, Stem.find('_', A + 1) - A - 1);
    const bool Is1080 = T0 == "1080" || T1 == "1080";
    const bool Is4k = T0 == "4k" || T1 == "4k";
    if (Is1080) return Res == "1080";
    if (Is4k) return Res == "4k";
    return true;
}


namespace
{
    std::unique_ptr<XImageDDS> TranslateDds(const ImageInfo& Img, std::unique_ptr<uint8_t[]>& Data, uint32_t Size,
                                            uint32_t Width, uint32_t Height, uint8_t Levels, bool Cube);

    // A streamed image read from the packages: true when it is one (else BuildDds, the zone's own
    // pixels); Finish then gives the package object, decompressed on whatever thread calls it.
    bool ReadStreamed(const ImageInfo& Img, CoDPackageCache* Packages, CoDPackageCache::PackageObjectFinish& Finish)
    {
        const bool InZone = !Img.Streamed && Img.PayloadPos >= 0;
        if (InZone || Packages == nullptr || Img.MipHash == 0 || Img.MipSize == 0) return false;
        Finish = Packages->ReadPackageObject(Img.MipHash, (int32_t)Img.MipSize);
        return true;
    }

    // An image as DDS: in-zone pixels from the zone, streamed ones from the packages by the widest
    // mip's key. Null when neither is there; FromPackages tells which path it took.
    std::unique_ptr<XImageDDS> BuildDds(ByteView Zone, const ImageInfo& Img,
                                        CoDPackageCache* Packages, bool& FromPackages)
    {
        FromPackages = false;
        const bool Cube = Img.MapType == 4 || Img.MapType == 5;
        std::unique_ptr<uint8_t[]> Data;
        uint32_t Size = 0, Width = Img.Width, Height = Img.Height;
        uint8_t Levels = std::max<uint8_t>(1, Img.Mips);
        if (!Img.Streamed && Img.PayloadPos >= 0)
        {
            // a cube map keeps its six faces; an array keeps its first layer
            const uint32_t Layers = (!Cube && Img.MapType != 3 && Img.Depth > 1) ? Img.Depth : 1;
            Size = Img.PayloadSize / Layers;
            Data = std::make_unique_for_overwrite<uint8_t[]>(Size);
            std::memcpy(Data.get(), Zone.data() + Img.PayloadPos, Size);
        }
        else if (Packages != nullptr && Img.MipHash != 0 && Img.MipSize != 0)
        {
            Data = Packages->ExtractPackageObject(Img.MipHash, (int32_t)Img.MipSize, Size);
            Width = Img.MipWidth;
            Height = Img.MipHeight;
            Levels = 1;
            FromPackages = Data && Size;
        }
        return TranslateDds(Img, Data, Size, Width, Height, Levels, Cube);
    }

    // An image's pixels as DDS (BuildDds' last step). A normal map (its semantic 4: X in red, Y in
    // green, blue not its Z, 0-40) has its Z rebuilt when "patchnormals" is on. Measured over
    // mp_firingrange2_alt (2026-11-12): the 88 images its first 39 models' materials use as normal
    // map are semantic 4, and the 1237 semantic 4 images all BC7 UNORM; the format alone does not
    // tell, BC7 UNORM holds proxy albedos (semantic 16) and water colours (1) too.
    constexpr uint8_t NormalMapSemantic = 4;
    std::unique_ptr<XImageDDS> TranslateDds(const ImageInfo& Img, std::unique_ptr<uint8_t[]>& Data, uint32_t Size,
                                            uint32_t Width, uint32_t Height, uint8_t Levels, bool Cube)
    {
        if (!Data || Size == 0) return nullptr;
        // as GameBlackOps4::LoadXImage: the sRGB BC formats written as their UNORM twins
        uint32_t Format = Img.Format;
        switch (Format)
        {
        case 72: Format = 71; break;
        case 75: Format = 74; break;
        case 78: Format = 77; break;
        case 99: Format = 98; break;
        default: break;
        }
        auto Dds = CoDRawImageTranslator::TranslateBC(Data, Size, Width, Height, static_cast<uint8_t>(Format), Levels, Cube);
        if (Dds && Img.Semantic == NormalMapSemantic && SettingsManager::GetSetting("patchnormals", "true") == "true")
            Dds->ImagePatchType = ImagePatch::Normal_Expand;
        return Dds;
    }
}

ExportStats ExportImages(ByteView Zone, const ZoneAssets& Assets,
                         const std::string& OutDir, const NameTest& Wants,
                         CoDPackageCache* Packages, const StepFn& Step,
                         const std::function<void(const std::string&)>& OnReference)
{
    std::error_code Ec;
    fs::create_directories(OutDir, Ec);
    ExportStats S;
    // Streamed images are read in the order they lie in the packages (package, offset), not in
    // asset order: on a spinning disk every out-of-order read is a seek. In-zone images need no
    // read and go first. GH_BO4_UNSORTED=1 keeps asset order, for comparing the two.
    std::vector<size_t> Order(Assets.Images.size());
    for (size_t I = 0; I < Order.size(); I++) Order[I] = I;
    if (Packages != nullptr && GetEnvironmentVariableA("GH_BO4_UNSORTED", nullptr, 0) == 0)
    {
        std::vector<std::pair<uint32_t, uint64_t>> Where(Assets.Images.size(), {0, 0});
        for (size_t I = 0; I < Assets.Images.size(); I++)
        {
            const ImageInfo& Img = Assets.Images[I];
            uint32_t Pkg = 0;
            uint64_t Off = 0;
            if (Img.MipHash != 0 && Packages->Locate(Img.MipHash, Pkg, Off)) Where[I] = {Pkg + 1, Off};
        }
        std::stable_sort(Order.begin(), Order.end(), [&](size_t A, size_t B) { return Where[A] < Where[B]; });
    }

    // --image-format (setting "exportimg"): DDS writes the texture as stored; PNG/TGA decode the BC
    // blocks and encode - the CPU half of the work, done by the sink's pool while this thread reads
    // in disk order. Same bytes already exported (this zone or an earlier one) become a link: keyed
    // by content, not name, as a fifth of the names shared across zones are different images.
    //
    // A streamed image is only read here; the sink's pool decompresses and translates it (BuildDds'
    // other half), so the next read is issued meanwhile. What the pool finds missing is counted
    // there and its samples kept in read order, as the loop keeps them.
    struct Pooled
    {
        std::mutex Lock;
        std::atomic<size_t> FromPackages{ 0 };
        std::vector<std::pair<size_t, std::string>> Missing;   // read order, why
    };
    const auto P = std::make_shared<Pooled>();
    const auto Why = [](const ImageInfo& Img) {
        char Text[256] = {};
        snprintf(Text, sizeof(Text), "%s streamed=%d payload=%u at=%lld mips=%u mip_hash=%llx mip_size=%u %ux%u",
                 Img.Name.c_str(), Img.Streamed ? 1 : 0, Img.PayloadSize, (long long)Img.PayloadPos,
                 Img.Mips, (unsigned long long)Img.MipHash, Img.MipSize, Img.MipWidth, Img.MipHeight);
        return std::string(Text);
    };
    ExportWriters::ImageSink Sink;
    const std::string& Ext = Sink.Extension();
    std::set<std::string> Referenced, Defined;
    for (size_t N = 0; N < Order.size(); N++)
    {
        const size_t Index = Order[N];
        const ImageInfo& Img = Assets.Images[Index];
        if (Step && !Step(N, Order.size(), Img.Name)) break;
        if (Wants && !Wants(Img.Name)) continue;
        S.Images++;
        if (IsReference(Img))
        {
            S.References++;
            Referenced.insert(Img.Name);
            continue;
        }
        Defined.insert(Img.Name);
        const std::string Path = (fs::path(OutDir) / (SafeFileName(Img.Name) + Ext)).string();
        if (Sink.LinkIfKnown(ContentKey(Zone, Img, Ext), Path, Index)) continue;
        if (FilledAtRuntime(Img))
        {
            S.Runtime++;
            continue;
        }
        CoDPackageCache::PackageObjectFinish Finish;
        if (ReadStreamed(Img, Packages, Finish))
        {
            Sink.Write([P, &Img, &Why, N, Finish = std::move(Finish)]() -> std::unique_ptr<XImageDDS> {
                uint32_t Size = 0;
                auto Data = Finish(Size);
                if (Data && Size) P->FromPackages++;
                auto Dds = TranslateDds(Img, Data, Size, Img.MipWidth, Img.MipHeight, 1, Img.MapType == 4 || Img.MapType == 5);
                if (!Dds)
                {
                    std::lock_guard<std::mutex> G(P->Lock);
                    P->Missing.emplace_back(N, Why(Img));
                }
                return Dds;
            }, Path);
            continue;
        }
        bool FromPackages = false;
        auto Dds = BuildDds(Zone, Img, Packages, FromPackages);
        if (FromPackages) S.FromPackages++;
        if (!Dds)
        {
            std::lock_guard<std::mutex> G(P->Lock);
            P->Missing.emplace_back(N, Why(Img));
            continue;
        }
        Sink.Write(std::move(Dds), Path);
    }
    const auto Written = Sink.Finish(
        [&](size_t Index) {
            bool FromPackages = false;
            auto Dds = BuildDds(Zone, Assets.Images[Index], Packages, FromPackages);
            if (FromPackages) S.FromPackages++;
            return Dds;
        },
        S.Missing,
        [&](size_t Index) { return ContentKey(Zone, Assets.Images[Index], Ext); });
    // the pool done: what it found missing, the first samples in read order
    S.FromPackages += P->FromPackages;
    std::sort(P->Missing.begin(), P->Missing.end());
    S.Missing += P->Missing.size();
    for (size_t K = 0; K < P->Missing.size() && S.MissingSamples.size() < 12; K++)
        S.MissingSamples.push_back(std::move(P->Missing[K].second));
    S.Written += Written.Written;
    S.Failed += Written.Failed;
    S.Linked += Written.Linked;
    // a reference to an image this zone also holds whole is no dependency
    if (OnReference)
        for (const auto& Name : Referenced)
            if (!Defined.count(Name)) OnReference(Name);
    return S;
}


namespace
{
    // for the image handler below, the zone being served (one per thread)
    thread_local ByteView LiveZoneBytes;   // the zone served, empty when none
    thread_local std::unordered_map<int64_t, const ImageInfo*> LiveImages;

    // CoDAssets' image handler during a disk export: the image the pointer names, read the disk
    // way (GameBlackOps4::LoadXImage would read the runtime-only loaded-mip fields, random on
    // disk - a multi-GB read once)
    std::unique_ptr<XImageDDS> DiskXImage(const XImage_t& Image)
    {
        constexpr uintptr_t Base = VirtualGameSession::Base;
        if (LiveZoneBytes.empty() || Image.ImagePtr < Base) return nullptr;
        auto It = LiveImages.find(static_cast<int64_t>(Image.ImagePtr - Base));
        if (It == LiveImages.end()) return nullptr;
        bool FromPackages = false;
        return BuildDds(LiveZoneBytes, *It->second, CoDAssets::GamePackageCache.get(), FromPackages);
    }

}

VirtualGameSession::Handlers LiveHandlers()
{
    static std::once_flag Setup;
    std::call_once(Setup, []() { GameBlackOps4::PerformInitialSetup(); });
    return { DiskStringEntry, DiskXImage };
}

void ServeZone(ByteView Zone, const ZoneAssets& Assets)
{
    ReadZoneStrings(Zone);
    LiveZoneBytes = Zone;
    LiveImages.clear();
    for (const ImageInfo& I : Assets.Images) LiveImages[I.Pos] = &I;
}

void EndServe()
{
    LiveZoneBytes = {};
    LiveImages.clear();
    BesideStrings = nullptr;
}

void ServeBesideStrings(const std::vector<std::string>* Strings)
{
    BesideStrings = Strings;
}

std::string LiveName(uint64_t Hash, const char* Prefix)
{
        const auto Found = GameBlackOps4::AssetNameCache.NameDatabase.find(Hash);
        if (Found != GameBlackOps4::AssetNameCache.NameDatabase.end())
            return FileSystems::GetFileNamePurgeExtensions(Found->second);
        char Fallback[40] = {};
        snprintf(Fallback, sizeof(Fallback), "%s_%llx", Prefix, (unsigned long long)Hash);
        return Fallback;
}

namespace
{
    void NoteFailure(ExportStats& S, const char* Kind, const std::string& Name, int64_t Pos, int Code)
    {
        S.Failed++;
        if (S.MissingSamples.size() >= 12) return;
        char Why[256] = {};
        snprintf(Why, sizeof(Why), "%s %s at %#llx result=%d%s", Kind, Name.c_str(),
                 (unsigned long long)Pos, Code < 0 ? 2 : Code, Code < 0 ? " (crashed)" : "");
        S.MissingSamples.push_back(Why);
    }
}

ExportStats ExportSounds(CoDPackageCache* Packages, const std::string& Zone, const std::string& OutDir,
                         const NameTest& Wants, const StepFn& Step, const HeaderFn& Headers)
{
    ExportStats S;
    CoDFileSystem* FS = Packages ? Packages->GetFileSystem() : nullptr;
    if (FS == nullptr) return S;
    const Bo4SoundBanks::Zone Banks = Bo4SoundBanks::Read(*FS, Zone);
    for (const auto& Why : Banks.Failures) NoteFailure(S, "bank", Why, 0, 2);

    // the entries' samples read from the banks in place (Bo4SoundBanks::Reader), in bank order, on
    // this thread; decoded and written by the sink's pool. CoDAssets::Game is left alone: the
    // reader is handed to the sink.
    const auto Reader = Bo4SoundBanks::Reader(*FS);

    const bool UseIndex = SettingsManager::GetSetting("usesabindexbo4", "false") == "true";
    ExportWriters::SoundSink Sink;
    const std::string Extension = ExportWriters::SoundExtension(Sink.Format());
    std::error_code Ec;
    for (size_t N = 0; N < Banks.Entries.size(); N++)
    {
        const Bo4SoundBanks::Entry& E = Banks.Entries[N];
        const Bo4SoundBanks::Bank& Bank = Banks.Banks[E.Bank];
        const std::string Name = Bo4SoundBanks::NameOf(E.Key, Bank.Language);
        CoDSound_t Sound;
        Sound.AssetName = !Name.empty() ? FileSystems::GetFileNamePurgeExtensions(Name)
                        : UseIndex ? std::format("{}.{}", Bank.File, E.Index) : std::format("xsound_{:x}", E.Key);
        Sound.FullPath = Bo4SoundBanks::Folder(Name, Bank.Language);
        Sound.BankFile = Bank.Path;
        Sound.AssetPointer = E.Offset;
        Sound.AssetSize = E.Size;
        Sound.FrameRate = E.Rate;
        Sound.FrameCount = E.Frames;
        Sound.ChannelsCount = E.Channels;
        Sound.Length = E.Rate ? (uint32_t)(1000.0 * E.Frames / E.Rate) : 0;
        Sound.DataType = SoundDataTypes::FLAC_WithHeader;
        Sound.AssetType = WraithAssetType::Sound;
        Sound.AssetStatus = WraithAssetStatus::Loaded;
        Sound.IsFileEntry = true;
        if (Step && !Step(N, Banks.Entries.size(), Sound.AssetName)) break;
        if (Wants && !Wants(Sound.AssetName)) continue;
        // a placeholder: no bank of its language holds samples for that key
        if (E.Size == 0)
        {
            S.Empty++;
            continue;
        }
        S.Images++;
        const fs::path Dir = fs::path(OutDir) / Sound.FullPath;
        if (Headers)
        {
            // a dry run: the entry as its bank's table gives it (a whole FLAC file)
            DiskGame::SoundHeader H;
            H.Name = (Dir / Sound.AssetName).lexically_relative(OutDir).string();
            H.Is = DiskGame::SoundHeader::Form::Flac;
            H.Stored = E.Size;
            H.Rate = E.Rate, H.Channels = E.Channels, H.Frames = E.Frames;
            Headers(H);
            S.Written++;
            continue;
        }
        ExportWriters::MakeDirs(Dir);
        Sink.Export(Reader.get(), Sound, Dir.string(), Extension, [&S, Name = Sound.AssetName, Offset = E.Offset](int Code, const std::string&) {
            if (Code == static_cast<int>(ExportGameResult::Success)) S.Written++;
            else NoteFailure(S, "sound", Name, static_cast<int64_t>(Offset), Code);
        });
    }
    Sink.Finish();
    return S;
}

std::vector<MaterialImage> MaterialImages(ByteView Zone, const ZoneAssets& Assets)
{
    // BO4XMaterial: name hash at 0, image table pointer at 0x38, image count u8 at 0x130; each
    // table entry (0x20) is BO4XMaterialImage: image pointer at 0, semantic hash u32 at 8
    std::unordered_map<int64_t, int64_t> Link(Assets.Links.begin(), Assets.Links.end());
    std::vector<MaterialImage> Out;
    for (const auto& [Hash, Pos] : Assets.Materials)
    {
        const auto Table = Link.find(Pos + 0x38);
        if (Table == Link.end()) continue;
        const uint8_t Count = At<uint8_t>(Zone, Pos + 0x130);
        for (uint32_t K = 0; K < Count; K++)
        {
            const int64_t Entry = Table->second + 0x20 * static_cast<int64_t>(K);
            MaterialImage M;
            M.Material = Hash;
            M.Slot = K;
            M.Semantic = At<uint32_t>(Zone, Entry + 8);
            const auto Img = Link.find(Entry);
            if (Img != Link.end()) M.Image = At<uint64_t>(Zone, Img->second + 0x20) & 0xFFFFFFFFFFFFFFFull;
            Out.push_back(M);
        }
    }
    return Out;
}

namespace
{
    // the common zones a zone's level loads before it (CommonMaterials), not itself
    std::vector<std::string> CommonZonesOf(const std::string& Zone)
    {
        const std::string S = Lower(fs::path(Zone).stem().string());
        std::vector<std::string> Out;
        if (S.find("core_common") == std::string::npos) Out.push_back("core_common");
        for (const std::string Mode : { "zm_", "mp_", "wz_" })
            if ((S.rfind(Mode, 0) == 0 || S.find("_" + Mode) != std::string::npos) && S.find(Mode + "common") == std::string::npos)
                Out.push_back(Mode + "common");
        return Out;
    }

    // a common zone's fast file: beside Zone, else from the packages; "" when neither has it
    std::string CommonZoneFile(const std::string& Zone, const std::string& Name, CoDPackageCache* Packages, const std::string& FfCache)
    {
        std::error_code Ec;
        std::string Error;
        std::string Ff = (fs::path(Zone).parent_path() / (Name + ".ff")).string();
        if (fs::exists(Ff, Ec)) return Ff;
        const auto Pulled = Packages ? TreyarchPackages::ExtractFastFiles(Packages, Name + ".ff", FfCache, Error) : std::vector<std::string>();
        return Pulled.empty() ? std::string() : Pulled.front();
    }

    // the zone's full materials; the first occurrence of a name gives its images
    MaterialBook BookOf(ByteView Zone, const ZoneAssets& Assets)
    {
        MaterialBook Book;
        std::vector<std::pair<uint64_t, uint32_t>>* Open = nullptr;
        for (const auto& M : MaterialImages(Zone, Assets))
        {
            if (M.Slot == 0)
            {
                const auto [It, New] = Book.try_emplace(M.Material);
                Open = New ? &It->second.Images : nullptr;
            }
            if (Open != nullptr && M.Image != 0) Open->emplace_back(M.Image, M.Semantic);
        }
        for (auto It = Book.begin(); It != Book.end();) It = It->second.Images.empty() ? Book.erase(It) : std::next(It);
        // the technique set (+0x30, its name hash at 0) and the constant blob (+0x120 size, +0x128 bytes)
        std::unordered_map<int64_t, int64_t> Link(Assets.Links.begin(), Assets.Links.end());
        for (const auto& [Hash, Pos] : Assets.Materials)
        {
            const auto Entry = Book.find(Hash);
            if (Entry == Book.end() || Entry->second.Techset != 0) continue;
            if (const auto Ts = Link.find(Pos + 0x30); Ts != Link.end()) Entry->second.Techset = At<uint64_t>(Zone, Ts->second) & 0xFFFFFFFFFFFFFFFull;
            const uint64_t Size = At<uint64_t>(Zone, Pos + 0x120);
            const auto Data = Link.find(Pos + 0x128);
            if (Data != Link.end() && Size > 0 && Size <= 0x4000 && Data->second + static_cast<int64_t>(Size) <= static_cast<int64_t>(Zone.size()))
                Entry->second.Constants.assign(Zone.begin() + Data->second, Zone.begin() + Data->second + static_cast<int64_t>(Size));
        }
        return Book;
    }

    bool LoadBook(const std::string& Path, MaterialBook& Book)
    {
        std::ifstream In(Path, std::ios::binary);
        uint64_t Count = 0;
        if (!In.read(reinterpret_cast<char*>(&Count), 8)) return false;
        for (uint64_t K = 0; K < Count; K++)
        {
            uint64_t Hash = 0;
            uint32_t N = 0;
            if (!In.read(reinterpret_cast<char*>(&Hash), 8) || !In.read(reinterpret_cast<char*>(&N), 4)) return false;
            auto& M = Book[Hash];
            M.Images.resize(N);
            for (auto& [Image, Semantic] : M.Images)
                if (!In.read(reinterpret_cast<char*>(&Image), 8) || !In.read(reinterpret_cast<char*>(&Semantic), 4)) return false;
            uint32_t Bytes = 0;
            if (!In.read(reinterpret_cast<char*>(&M.Techset), 8) || !In.read(reinterpret_cast<char*>(&Bytes), 4) || Bytes > 0x4000) return false;
            M.Constants.resize(Bytes);
            if (Bytes && !In.read(reinterpret_cast<char*>(M.Constants.data()), Bytes)) return false;
        }
        return true;
    }

    void SaveBook(const std::string& Path, const MaterialBook& Book)
    {
        const std::string Temp = Path + ".tmp";
        {
            std::ofstream Out(Temp, std::ios::binary | std::ios::trunc);
            const uint64_t Count = Book.size();
            Out.write(reinterpret_cast<const char*>(&Count), 8);
            for (const auto& [Hash, M] : Book)
            {
                const uint32_t N = static_cast<uint32_t>(M.Images.size());
                Out.write(reinterpret_cast<const char*>(&Hash), 8);
                Out.write(reinterpret_cast<const char*>(&N), 4);
                for (const auto& [Image, Semantic] : M.Images)
                {
                    Out.write(reinterpret_cast<const char*>(&Image), 8);
                    Out.write(reinterpret_cast<const char*>(&Semantic), 4);
                }
                const uint32_t Bytes = static_cast<uint32_t>(M.Constants.size());
                Out.write(reinterpret_cast<const char*>(&M.Techset), 8);
                Out.write(reinterpret_cast<const char*>(&Bytes), 4);
                if (Bytes) Out.write(reinterpret_cast<const char*>(M.Constants.data()), Bytes);
            }
            if (!Out) return;
        }
        std::error_code Ec;
        fs::rename(Temp, Path, Ec);
    }
}

std::vector<std::shared_ptr<const MaterialBook>> CommonMaterials(const std::string& Zone, CoDPackageCache* Packages,
                                                                 const std::string& FfCache, const std::string& BookDir)
{
    static std::mutex Lock;
    static std::map<std::string, std::shared_ptr<const MaterialBook>> Kept;   // by book file
    std::vector<std::shared_ptr<const MaterialBook>> Out;
    std::string Error;
    const ExportWriters::LoadedProfile* Profile = ExportWriters::ZoneProfile("bo4", Error);
    if (Profile == nullptr) return Out;
    const std::string Key = ProfileKey(*Profile);
    std::error_code Ec;
    fs::create_directories(BookDir, Ec);
    for (const std::string& Name : CommonZonesOf(Zone))
    {
        const std::string Ff = CommonZoneFile(Zone, Name, Packages, FfCache);
        if (Ff.empty()) continue;
        const fs::path Fd = fs::path(Ff).replace_extension(".fd");
        const uint64_t Sizes = fs::file_size(Ff, Ec) * 31 + (fs::exists(Fd, Ec) ? fs::file_size(Fd, Ec) : 0);
        const std::string File = (fs::path(BookDir) / (Name + "_" + Key + "_" + std::to_string(Sizes) + ".v2.book")).string();
        std::lock_guard<std::mutex> Guard(Lock);
        if (const auto It = Kept.find(File); It != Kept.end())
        {
            Out.push_back(It->second);
            continue;
        }
        auto Book = std::make_shared<MaterialBook>();
        if (!LoadBook(File, *Book))
        {
            Book->clear();
            ZoneBytes Bytes;
            ZoneAssets Assets;
            if (!LoadZone(Ff, Bytes, Error) || !ReadZone(Bytes, "bo4", Assets, Error)) continue;
            *Book = BookOf(Bytes, Assets);
            SaveBook(File, *Book);
        }
        Kept[File] = Book;
        Out.push_back(std::move(Book));
    }
    return Out;
}

std::vector<std::string> CommonZoneFiles(const std::string& Zone, CoDPackageCache* Packages, const std::string& FfCache)
{
    std::vector<std::string> Names = CommonZonesOf(Zone);
    std::reverse(Names.begin(), Names.end());
    if (Lower(fs::path(Zone).stem().string()) != "core_bootstrap") Names.emplace_back("core_bootstrap");
    std::vector<std::string> Out;
    for (const std::string& Name : Names)
        if (std::string Ff = CommonZoneFile(Zone, Name, Packages, FfCache); !Ff.empty()) Out.push_back(std::move(Ff));
    return Out;
}

std::vector<AssetRef> AssetRefs(const ZoneAssets& Assets)
{
    std::unordered_map<int64_t, const std::string*> RootAt;
    for (const auto& [Type, Pos] : Assets.Roots) RootAt.emplace(Pos, &Type);
    // zone-level assets in zone order: the owner of a field is the last one starting at or before it
    std::vector<std::pair<int64_t, const std::string*>> Top;
    for (const auto& [Type, Pos] : Assets.Assets) Top.emplace_back(Pos, &Type);
    std::sort(Top.begin(), Top.end());
    std::vector<AssetRef> Out;
    for (const auto& [Field, Target] : Assets.Links)
    {
        const auto T = RootAt.find(Target);
        if (T == RootAt.end()) continue;
        auto O = std::upper_bound(Top.begin(), Top.end(), std::make_pair(Field, static_cast<const std::string*>(nullptr)),
                                  [](const auto& A, const auto& B) { return A.first < B.first; });
        if (O == Top.begin()) continue;
        --O;
        if (O->first == Target) continue;          // a pointer inside an asset to itself
        Out.push_back({*O->second, O->first, *T->second, Target});
    }
    return Out;
}
}
