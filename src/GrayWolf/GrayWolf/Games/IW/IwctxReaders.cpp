#include "stdafx.h"

#include "IwctxReaders.h"

#include "CoDAssets.h"
#include "CoDRawImageTranslator.h"
#include "CoDXAnimReader.h"
#include "DiskGameSizes.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "Games/IW/IwEntityKeys.h"
#include "FileSystems.h"
#include "Languages.h"
#include "MapLive.h"
#include "NameDbUpdater.h"
#include "SABSupport.h"
#include "SettingsManager.h"
#include "Strings.h"
#include "WraithNameIndex.h"
#include "ZonekitZone.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "Games/Common/Adm3.h"
#include "Games/Common/ImpulseResponse.h"
#include "Games/Common/StringCipher.h"

#define XXH_INLINE_ALL
#include <xxhash.h>

namespace
{
    template <class T>
    T Read(uint64_t Address)
    {
        return CoDAssets::GameInstance->Read<T>(Address);
    }

    // a pointer the served zone holds: a reference it does not hold keeps its raw value (a hash or
    // a key, bit 63 or high bits set), which no read reaches
    bool Mapped(uint64_t Address)
    {
        uint8_t B = 0;
        return Address != 0 && (Address >> 48) == 0 && CoDAssets::GameInstance->Read(&B, Address, 1) == 1;
    }
}

void IwctxReaders::UnpackNormalQuat(uint32_t Packed, float (&Normal)[3])
{
    // the quaternion's three smallest components (the dropped one's index in the top two bits),
    // then up (0, 0, 1) rotated by it
    const float A = ((((Packed >> 0) & 0x3FF) / 511.5f) - 1.0f) / 1.4142135f;
    const float B = ((((Packed >> 10) & 0x3FF) / 511.5f) - 1.0f) / 1.4142135f;
    const float C = ((((Packed >> 20) & 0x1FF) / 255.5f) - 1.0f) / 1.4142135f;
    const float D = std::sqrt(std::max(0.0f, 1.0f - A * A - B * B - C * C));
    float X, Y, Z, W;
    switch (Packed >> 30)
    {
    case 0: X = D, Y = A, Z = B, W = C; break;
    case 1: X = A, Y = D, Z = B, W = C; break;
    case 2: X = A, Y = B, Z = D, W = C; break;
    default: X = A, Y = B, Z = C, W = D; break;
    }
    // up rotated: v + 2 * q.xyz x (q.xyz x v + w v), v = (0, 0, 1)
    const float Ax = Y, Ay = -X, Az = W;
    const float Bx = Y * Az - Z * Ay, By = Z * Ax - X * Az, Bz = X * Ay - Y * Ax;
    Normal[0] = Bx + Bx, Normal[1] = By + By, Normal[2] = 1.0f + Bz + Bz;
}

namespace
{
    // A level's bytes per row of blocks (4x4 for BC, one pixel row otherwise) and its row count, 0
    // for a format TranslateBC does not write
    bool RowLayout(uint32_t Dxgi, uint32_t W, uint32_t H, uint32_t& Row, uint32_t& Rows)
    {
        uint32_t Block = 0, Pixel = 0;
        if ((Dxgi >= 70 && Dxgi <= 72) || (Dxgi >= 79 && Dxgi <= 81)) Block = 8;            // BC1, BC4
        else if ((Dxgi >= 73 && Dxgi <= 78) || (Dxgi >= 82 && Dxgi <= 84) || (Dxgi >= 94 && Dxgi <= 99)) Block = 16;   // BC2, 3, 5, 6, 7
        else if (Dxgi == 2) Pixel = 16;
        else if (Dxgi == 10 || Dxgi == 11) Pixel = 8;
        else if (Dxgi == 24 || Dxgi == 26 || Dxgi == 28 || Dxgi == 29 || Dxgi == 34 || Dxgi == 87) Pixel = 4;
        else if (Dxgi == 56 || Dxgi == 57) Pixel = 2;
        else if (Dxgi == 61 || Dxgi == 62 || Dxgi == 65) Pixel = 1;
        else return false;
        Row = Block ? (W + 3) / 4 * Block : W * Pixel;
        Rows = Block ? (H + 3) / 4 : H;
        return true;
    }

    // A streamed level whose rows are padded to 256 bytes (Modern Warfare 4's: a 160x160 BC7 icon's
    // 640-byte block rows stored as 768, which read tight drew it as slanted bands) made tight; a
    // level stored tight, or of a size neither layout gives, kept as it is
    void Unpad(std::unique_ptr<uint8_t[]>& Data, uint32_t& Size, uint32_t Dxgi, uint32_t W, uint32_t H)
    {
        uint32_t Row = 0, Rows = 0;
        if (!RowLayout(Dxgi, W, H, Row, Rows) || Row % 256 == 0) return;
        const uint32_t Padded = (Row + 255) & ~255u;
        if ((uint64_t)Rows * Padded != Size) return;
        auto Tight = std::make_unique<uint8_t[]>((size_t)Rows * Row);
        for (uint32_t R = 0; R < Rows; R++) std::memcpy(Tight.get() + (size_t)R * Row, Data.get() + (size_t)R * Padded, Row);
        Data = std::move(Tight), Size = Rows * Row;
    }
}

std::unique_ptr<XImageDDS> IwctxReaders::LoadXImage(const XImage_t& Image, const uint8_t* Formats, uint32_t FormatCount)
{
    constexpr int64_t InZoneSize = 0x18, Width = 0x20, Height = 0x22, Format = 0x2a, MipCount = 0x2e, Mips = 0x30, Pixels = 0x38;
    const uint64_t At = Image.ImagePtr;
    const uint8_t Fmt = Read<uint8_t>(At + Format);
    const uint32_t Dxgi = Fmt < FormatCount ? Formats[Fmt] : 0;
    if (Dxgi == 0) return nullptr;
    const uint16_t W = Read<uint16_t>(At + Width), H = Read<uint16_t>(At + Height);
    const uint64_t InZone = Read<uint64_t>(At + Pixels);
    const uint32_t Size = Read<uint32_t>(At + InZoneSize);
    if (InZone != 0 && Size != 0)
    {
        auto Data = std::make_unique<uint8_t[]>(Size);
        if (CoDAssets::GameInstance->Read(Data.get(), InZone, Size) != Size) return nullptr;
        uint32_t Got = Size;
        Unpad(Data, Got, Dxgi, W, H);
        return CoDRawImageTranslator::TranslateBC(Data, Got, W, H, Dxgi);
    }
    const uint64_t MipsAt = Read<uint64_t>(At + Mips);
    const uint32_t Count = Read<uint8_t>(At + MipCount) & 0xF;
    if (MipsAt == 0 || Count == 0 || CoDAssets::GamePackageCache == nullptr) return nullptr;
    if (FILE* Dbg = Maps::DebugFile())
        for (uint32_t K = 0; K < Count; K++)
        {
            const uint64_t Key = Read<uint64_t>(MipsAt + K * 24);
            std::fprintf(Dbg, "[image] %llx %ux%u fmt %u mip %u key %016llx packed %016llx exists %d\n", (unsigned long long)Read<uint64_t>(At), W, H, Fmt, K,
                         (unsigned long long)Key, (unsigned long long)Read<uint64_t>(MipsAt + K * 24 + 16), (int)CoDAssets::GamePackageCache->Exists(Key));
        }
    // the largest level the packages hold (the last record is the full size; a package object
    // holds its level alone)
    for (uint32_t K = Count; K-- > 0;)
    {
        const uint64_t Key = Read<uint64_t>(MipsAt + K * 24);
        if (!CoDAssets::GamePackageCache->Exists(Key)) continue;
        uint32_t Got = 0;
        auto Data = CoDAssets::GamePackageCache->ExtractPackageObject(Key, Got);
        if (Data == nullptr || Got == 0) continue;
        const uint32_t Shift = Count - 1 - K, Lw = std::max(1u, (uint32_t)W >> Shift), Lh = std::max(1u, (uint32_t)H >> Shift);
        Unpad(Data, Got, Dxgi, Lw, Lh);
        return CoDRawImageTranslator::TranslateBC(Data, Got, Lw, Lh, Dxgi);
    }
    return nullptr;
}

void IwctxReaders::PrefetchImages(const std::vector<uint64_t>& Images, const std::function<bool(size_t, size_t)>& Progress)
{
    if (CoDAssets::GamePackageCache == nullptr) return;
    // each streamed image's full-size level (the last mip record), the one LoadXImage reads first
    std::vector<uint64_t> Keys;
    for (const uint64_t At : Images)
    {
        if (Read<uint64_t>(At + 0x38) != 0 && Read<uint32_t>(At + 0x18) != 0) continue;
        const uint64_t MipsAt = Read<uint64_t>(At + 0x30);
        const uint32_t Count = Read<uint8_t>(At + 0x2e) & 0xF;
        if (MipsAt != 0 && Count != 0) Keys.push_back(Read<uint64_t>(MipsAt + (Count - 1) * 24));
    }
    CoDAssets::GamePackageCache->Prefetch(Keys, Progress);
}

namespace
{
    // why this thread's last ReadXSound gave no sound, or what its frames failed at (ExportSounds' report)
    thread_local std::string SoundWhy;
    // the ADM3 object this thread's last ReadXSound found instead of Opus (Adm3.h), empty if none
    thread_local std::vector<uint8_t> SoundAdm3;
    // this thread's last ReadXSound gave an impulse response (ImpulseResponse.h)
    thread_local bool SoundWasIr = false;

    // a seek table of Bytes at At, its packets after it: the first entry 0, the second the end of the first packet {u16 size, packet}
    bool SeekTableAt(const uint8_t* Data, size_t Size, size_t At, size_t Bytes)
    {
        if (Bytes < 4 || At > Size || Bytes + 3 > Size - At) return false;
        uint32_t First = 0, Second = 0;
        uint16_t Packet = 0;
        std::memcpy(&First, Data + At, 4);
        std::memcpy(&Packet, Data + At + Bytes, 2);
        if (First != 0 || Packet == 0 || Packet + size_t(2) > Size - At - Bytes) return false;
        if (Bytes < 8) return true;
        std::memcpy(&Second, Data + At + 4, 4);
        return Second == Packet + 2u;
    }
}

std::unique_ptr<XSound> IwctxReaders::ReadXSound(const CoDSound_t* Sound, const SoundLayout& L)
{
    const uint64_t At = Sound->AssetPointer;
    const SoundSource S = L.Where(Read<uint8_t>(At + L.Flags));
    const uint32_t Seek = Read<uint32_t>(At + SoundSeek), Loaded = Read<uint32_t>(At + SoundLoaded);
    const uint32_t Rate = Read<uint16_t>(At + L.Rate), Frames = Read<uint32_t>(At + SoundFrames);
    SoundWhy = "rate 0";
    if (Rate == 0) return nullptr;
    SoundWhy = "no data in the zone or the packages";
    std::unique_ptr<uint8_t[]> Data;
    std::unique_ptr<XSound> Ir;
    const uint8_t* Opus = nullptr;
    size_t Size = 0, Held = 0;
    // the .xsub object: its header (32 bytes {u64 0, u64 -4, u64 payload} when tagged; an untagged
    // object, as Black Ops 6's primed sounds' and every campaign one, has none), the seek table (u32
    // offsets), then the frames
    const auto FromKey = [&](int64_t KeyAt) {
        if (KeyAt < 0) return;
        if (CoDAssets::GamePackageCache == nullptr)
        {
            SoundWhy = ZonekitZone::StreamedNoInstall;
            return;
        }
        uint32_t Got = 0;
        const uint64_t Key = Read<uint64_t>(At + KeyAt);
        Data = CoDAssets::GamePackageCache->ExtractPackageObject(Key, Got);
        if (Data == nullptr || Got == 0)
        {
            SoundWhy = std::format(".xsub object {:016x} not in the installed packages", Key);
            return;
        }
        uint64_t Tag = 0;
        if (Got >= 16) std::memcpy(&Tag, Data.get() + 8, 8);
        const size_t Header = Tag == 0xFFFFFFFFFFFFFFFCull ? 32 : 0;
        // Modern Warfare 4's primed sounds: a PCM start of the sound between the header and the seek
        // table (its bytes at SoundPrimed), taken only where the table and the first packet agree there
        const size_t Primed = Header != 0 ? Read<uint32_t>(At + SoundPrimed) : 0;
        const size_t Table = Primed != 0 && !SeekTableAt(Data.get(), Got, Header, Seek) && SeekTableAt(Data.get(), Got, Header + Primed, Seek)
            ? Header + Primed : Header;
        const size_t Skip = Table + (size_t)Seek;
        // a few objects hold no Opus but an "ADM3" engine model (one frame, seek table 0; Black Ops
        // 6's zombies, Modern Warfare 4's vehicles): written by ExportSounds (Adm3.h)
        if (Got >= Header + 4 && std::memcmp(Data.get() + Header, "ADM3", 4) == 0)
        {
            SoundWhy = std::format(".xsub object {:016x} is an ADM3 engine model, not Opus", Key);
            SoundAdm3.assign(Data.get() + Header, Data.get() + Got);
            return;
        }
        // or a reverb impulse response as its convolution's spectra (codec 4, frame count 0)
        if (Got >= Header + 0x20 && ImpulseResponse::Is(Data.get() + Header, Got - Header))
        {
            SoundWhy = std::format(".xsub object {:016x}: an impulse response not read", Key);
            Ir = ImpulseResponse::Read(Data.get() + Header, Got - Header);
            SoundWasIr = Ir != nullptr;
            return;
        }
        if (Got >= Skip + 3)
            Opus = Data.get() + Skip, Size = std::min<size_t>(Loaded != 0 ? Loaded : Got - Skip, Got - Skip), Held = Got - Skip;
    };
    FromKey(S.Key);
    if (Ir) return Ir;
    // else the frames the zone keeps (primed, or loaded with it)
    if (Opus == nullptr && S.ZoneFrames >= 0 && Mapped(Read<uint64_t>(At + S.ZoneFrames)))
    {
        const uint32_t Got = Read<uint32_t>(At + S.ZoneSize);
        Data = std::make_unique<uint8_t[]>(std::max<size_t>(Got, 1));
        if (CoDAssets::GameInstance->Read(Data.get(), Read<uint64_t>(At + S.ZoneFrames), Got) != Got) return nullptr;
        Opus = Data.get(), Size = L.ZoneCappedByLoaded ? std::min<size_t>(Loaded != 0 ? Loaded : Got, Got) : Got, Held = Got;
    }
    if (Opus == nullptr && S.ZoneFrames >= 0 && Read<uint64_t>(At + S.ZoneFrames) == 0) FromKey(S.KeyElse);
    if (Ir) return Ir;
    if (Opus == nullptr || Size < 3) return nullptr;
    SoundWhy = "its Opus frames do not decode";
    // packets {u16 size, Opus packet}: the first one's TOC byte says mono or stereo
    const uint32_t Channels = (Opus[2] & 4) ? 2 : 1;
    return SABSupport::OpusPackets(Opus, Held, 0, Size, Rate, Channels, Frames, L.PreSkip);
}

std::string IwctxReaders::SoundFileOf(const std::string& Full)
{
    const std::filesystem::path P(Full);
    return (ExportNaming::SafeSubPath(P.parent_path()) / ExportNaming::SafeFileName(P.stem().string())).make_preferred().string();
}

void IwctxReaders::TellSound(const std::string& Full, uint64_t Bytes, uint32_t Rate, uint32_t Channels, uint64_t Frames,
                             std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out)
{
    DiskGame::SoundHeader H;
    H.Name = SoundFileOf(Full);
    H.Is = DiskGame::SoundHeader::Form::Opus;
    H.Stored = Bytes, H.Rate = Rate, H.Channels = Channels, H.Frames = Frames;
    Out.push_back({ { DiskGame::Kind::Sound, H.Name }, DiskGame::Sizes::SoundWeight(H) });
}

void IwctxReaders::TellSounds(ByteView Z, const std::vector<SoundEntry>& Sounds, std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out,
                              std::vector<int64_t>* At)
{
    std::unordered_set<std::string> Done;
    for (const auto& E : Sounds)
        if (Done.insert(E.Full).second)
        {
            TellSound(E.Full, ExportNaming::At<uint32_t>(Z, E.Pos + SoundLoaded), E.Rate, E.Channels, E.Frames, Out);
            if (At) At->push_back(E.Pos);
        }
}

void IwctxReaders::ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T, const std::string& Zone, const std::vector<SoundEntry>& Sounds)
{
    using DiskGame::Kind;
    auto& Kt = T.Kinds[Kind::Sound];
    // read here in the zone's order, decoded and written by the sink's pool
    ExportWriters::SoundSink Sink;
    const std::string Extension = ExportWriters::SoundExtension(Sink.Format());
    std::set<std::string> Done;
    for (size_t N = 0; N < Sounds.size(); N++)
    {
        const SoundEntry& E = Sounds[N];
        if (!C.Advance(N, Sounds.size(), E.Full)) break;
        if (!C.Wants(Kind::Sound, E.Full) || !Done.insert(E.Full).second) continue;
        Kt.Seen++;
        CoDSound_t Sound;
        Sound.AssetName = ExportNaming::SafeFileName(std::filesystem::path(E.Full).stem().string());
        Sound.FullPath = ExportNaming::SafeSubPath(std::filesystem::path(E.Full).parent_path()).string();
        Sound.AssetPointer = E.Address;
        Sound.FrameRate = E.Rate;
        Sound.FrameCount = E.Frames;
        Sound.IsFileEntry = false;
        Sound.DataType = SoundDataTypes::Opus_Interleaved;
        const std::string Dir = (std::filesystem::path(C.KindDir(Kind::Sound)) / Sound.FullPath).string();
        std::error_code Ec;
        std::filesystem::create_directories(Dir, Ec);
        SoundWhy.clear();
        SoundAdm3.clear();
        SoundWasIr = false;
        // a sound not read is reported on this thread (SoundWhy, thread local, says why); one not
        // written, on the pool's. An ADM3 engine model (not Opus) is written as its clips and tables (Adm3.h)
        Sink.Export(CoDAssets::Game, Sound, Dir, Extension, [&Kt, &T, &Zone, Dir, Stem = Sound.AssetName, Full = E.Full](int Code, const std::string& Crash) {
            if (Code == static_cast<int>(ExportGameResult::Success)) Kt.Written++;
            else if (Crash.empty() && !SoundAdm3.empty() && Adm3::Write(SoundAdm3.data(), SoundAdm3.size(), Dir, Stem, T.Counters)) Kt.Written++;
            else if (Crash.empty() && SoundWhy == ZonekitZone::StreamedNoInstall) T.Lacks(Zone, Kind::Sound, Full, SoundWhy);
            else T.Fail(Zone, Kind::Sound, Full, "code " + std::to_string(Code) + " " + (Crash.empty() ? SoundWhy : Crash));
        });
        if (SoundWasIr) Sink.Locked([&T]() { T.Counters["sounds_impulse_responses"]++; });
    }
    Sink.Finish();
}

std::vector<std::string> IwctxReaders::RawZoneStrings(ByteView Z, size_t ListSize)
{
    std::vector<std::string> Out;
    if (Z.size() < ListSize || ListSize < 0x10) return Out;
    uint32_t Count = 0;
    uint64_t Ptr = 0;
    std::memcpy(&Count, Z.data(), 4);
    std::memcpy(&Ptr, Z.data() + 8, 8);
    if (Ptr == 0) return Out;
    size_t Pos = ListSize + (size_t)Count * 8;
    for (uint32_t K = 0; K < Count && ListSize + 8 + K * 8ull <= Z.size(); K++)
    {
        uint64_t Slot = 0;
        std::memcpy(&Slot, Z.data() + ListSize + K * 8ull, 8);
        Out.emplace_back();
        if (Slot == 0 || ((Slot >> 61) & 1) == 0) continue;
        for (; Pos < Z.size() && Z[Pos] != 0; Pos++) Out.back().push_back((char)Z[Pos]);
        Pos++;
    }
    return Out;
}

std::vector<std::string> IwctxReaders::ZoneStrings(ByteView Z, const std::string& ProfileDir, size_t ListSize)
{
    auto Out = RawZoneStrings(Z, ListSize);
    if (Out.empty()) return Out;
    std::string Error;
    const auto* Cipher = StringCipher::Load(ProfileDir, Error);
    for (auto& S : Out)
        if (!S.empty() && !StringCipher::Decrypt(Cipher, S, S)) S.clear();
    return Out;
}

namespace
{
    std::mutex ScriptStringsLock;
    std::unordered_map<uint64_t, std::string> ScriptStrings;
    std::vector<std::string> ServedSlots;
}

uint64_t IwctxReaders::ScriptStringHash(const std::string& Text)
{
    return XXH3_64bits_withSeed(Text.data(), Text.size(), 0x100000001B3ull);
}

void IwctxReaders::RegisterScriptStrings(const std::vector<std::string>& Texts)
{
    std::lock_guard Guard(ScriptStringsLock);
    for (const auto& T : Texts)
        if (!T.empty()) ScriptStrings.emplace(ScriptStringHash(T), T);
}

std::string IwctxReaders::ScriptString(uint64_t Hash)
{
    {
        std::lock_guard Guard(ScriptStringsLock);
        ScriptStrings.emplace(ScriptStringHash("end"), "end");   // a script constant, in no zone's list
        if (const auto It = ScriptStrings.find(Hash); It != ScriptStrings.end()) return It->second;
    }
    return std::format("{:x}", Hash);
}

void IwctxReaders::ServeSlotStrings(const std::vector<std::string>& Slots)
{
    std::lock_guard Guard(ScriptStringsLock);
    ServedSlots = Slots;
}

std::string IwctxReaders::SlotScriptString(uint64_t Slot)
{
    std::lock_guard Guard(ScriptStringsLock);
    if (Slot < ServedSlots.size() && !ServedSlots[Slot].empty()) return ServedSlots[Slot];
    return std::format("string_{}", Slot);
}

std::string IwctxReaders::HashedName(const char* Type, uint64_t Hash)
{
    // the engine's fill-ins for a slot a material leaves empty: known without a name list, or every surface would read
    // them as its own maps (Black Ops 6's skins full of holes)
    static const std::map<uint64_t, std::string> FillIns = [] {
        std::map<uint64_t, std::string> Out;
        for (const char* Name : { "$white", "$black", "$identitynormalmap", "$identitypackednog" }) Out[AssetHash(Name)] = Name;
        return Out;
    }();
    if (const auto It = FillIns.find(Hash & 0x7FFFFFFFFFFFFFFFull); It != FillIns.end()) return It->second;
    constexpr uint64_t Mask = 0x7FFFFFFFFFFFFFFFull;   // 63-bit name hashes (bit 63: a reference)
    auto& Db = CoDAssets::AssetNameCache.NameDatabase;
    for (const uint64_t Key : { Hash & Mask, Hash & 0xFFFFFFFFFFFFFFFull })
        if (const auto It = Db.find(Key); It != Db.end()) return It->second;
    return std::format("{}_{:x}", Type, Hash & Mask);
}

uint64_t IwctxReaders::AssetHash(const std::string& Name)
{
    uint64_t H = 0x47F5817A5EF961BAull;
    for (char C : Name)
    {
        char L = (char)std::tolower((unsigned char)C);
        if (L == '\\') L = '/';
        H = (H ^ (uint8_t)L) * 0x100000001B3ull;
    }
    return H & 0x7FFFFFFFFFFFFFFFull;
}

std::vector<std::string> IwctxReaders::HashedAliases(DiskGame::Kind K, const std::string& Name)
{
    using DiskGame::Kind;
    const char* Prefix = K == Kind::Model ? "xmodel" : K == Kind::Anim ? "xanim" : K == Kind::Image ? "ximage" : K == Kind::Sound ? "xsound"
                       : K == Kind::Material ? "xmaterial" : K == Kind::Fx ? "vfx" : K == Kind::Script ? "script"
                       : K == Kind::Rawfile ? "rawfile" : K == Kind::Data ? "stringtable" : nullptr;
    std::vector<std::string> Out;
    if (Prefix == nullptr) return Out;
    const uint64_t Hash = AssetHash(Name);
    for (const char* P : { Prefix, "asset" })
    {
        if (Name.starts_with(std::string(P) + "_")) return {};
        for (const uint64_t H : { Hash, Hash & 0x0FFFFFFFFFFFFFFFull })
            if (std::string A = std::format("{}_{:x}", P, H); std::find(Out.begin(), Out.end(), A) == Out.end()) Out.push_back(std::move(A));
    }
    return Out;
}

void IwctxReaders::LoadNameIndexes()
{
    static std::once_flag Once;
    std::call_once(Once, [] {
        const auto Index = std::filesystem::path(FileSystems::GetApplicationPath()) / "package_index";
        for (const char* F : { "fnv1a_string.wni", "fnv1a_bones.wni", "fnv1a_v2_bones.wni" }) CoDAssets::StringCache.LoadIndex((Index / F).string());
        // the games name bones by the FNV-1a 64 of the name (the indexes key them by 32 bits): add those keys
        CoDAssets::StringCache.AddDerivedKeys("fnv1a64", [](const std::string& Name) {
            uint64_t H = 0xcbf29ce484222325ull;
            for (const unsigned char Ch : Name) H = (H ^ Ch) * 0x100000001b3ull;
            return H;
        });
        // fnv1a_localize.wni: localize key names, hashed as asset names are; hash-slinging-slasher's
        // names first (the files after it win for a key both give)
        for (const char* F : { NameDbUpdater::HashSlingerIw, "fnv1a_xmodels.wni", "fnv1a_v2_ximages.wni", "fnv1a_v2_xmaterials.wni", "fnv1a_v2_xanims.wni", "fnv1a_ximages.wni",
                               "fnv1a_xmaterials.wni", "fnv1a_xsounds.wni", "fnv1a_v2_xsounds.wni", "fnv1a_v2_animpkgs.wni", "fnv1a_localize.wni" })
            CoDAssets::AssetNameCache.LoadIndex((Index / F).string());
    });
}

void IwctxReaders::LoadGameNames(const std::vector<const char*>& Packages)
{
    static std::mutex Lock;
    static std::set<std::string> Loaded;
    const std::lock_guard<std::mutex> G(Lock);
    const auto Index = std::filesystem::path(FileSystems::GetApplicationPath()) / "package_index";
    for (const char* F : Packages)
        if (Loaded.insert(F).second) CoDAssets::AssetNameCache.LoadIndex((Index / F).string());
}

std::string IwctxReaders::MovieName(uint64_t Hash)
{
    static const WraithNameIndex& Films = *[] {
        auto* Index = new WraithNameIndex();
        Index->LoadIndex((std::filesystem::path(FileSystems::GetApplicationPath()) / "package_index" / "movie_names.wni").string());
        return Index;
    }();
    const auto It = Films.NameDatabase.find(Hash & 0x0FFFFFFFFFFFFFFFull);
    return It != Films.NameDatabase.end() ? It->second : HashedName("movie", Hash);
}

bool IwctxReaders::MayHoldMovies(const std::string& Zone)
{
    const std::string S = ExportNaming::Lower(std::filesystem::path(Zone).stem().string());
    if (S.ends_with("_tr") || S.find("techsets_") != std::string::npos || S.starts_with("srv_") || S.starts_with("ww_")) return false;
    if (Zone.find(".xpak") != std::string::npos) return false;   // Modern Warfare 4's cosmetic zones, in its packages
    return Languages::OfZone(Zone).empty();
}

bool IwctxReaders::MayHoldEffects(const std::string& Zone)
{
    return !ExportNaming::Lower(std::filesystem::path(Zone).stem().string()).ends_with("_tr");
}

DiskGame::CipherSource IwctxReaders::ScriptStringCipher(const char* Profile, const char* Exe)
{
    DiskGame::CipherSource S;
    S.Profile = Profile;
    S.Exe = Exe;
    S.Reads = [](const std::string& Zone) { return !Strings::ToLower(Zone).ends_with("_tr.ff"); };
    S.Strings = [Profile](const std::string&, ByteView Z, bool, std::vector<std::string>& Script, std::vector<std::string>&) {
        std::string Error;
        const auto* Tables = ExportWriters::ZoneProfile(Profile, Error);
        Script = RawZoneStrings(Z, Tables ? (size_t)Tables->Profile.Rules.ZoneLoadValue("asset_list_size", 0x30) : 0x30);
    };
    return S;
}

// GfxEntityPairs (0x40, 0x28451c0): counts u32 0 (pairs), 4 (keys), 0xc (vectors), 0x10 (string
// pool size); pairs 0x18 ({u16 at, u8 low key bits << 4, u8 type << 4 | high key bits}: type 0 a
// string in the pool, 2 a vector of three floats, 9 a new entity), keys 0x20 (a 64-bit hash each),
// vectors 0x30, string pool 0x38. Black Ops 6's map_game_objects holds one at 8 (its 0x60 struct's
// start), Black Ops 7's at 0x10 (0x3872410's 0x60 struct, the same 0x40 pairs 0x386c0e0);
// scriptbrushmodel one at 0x10 in both.
// A key is named by IwEntityKeys: the hash of its text (the multiplayer's salt after the first
// character, the campaign's after the name)
void IwctxReaders::EntityPairs(ByteView Img, int64_t Pairs, const std::function<int64_t(uint64_t)>& Off,
                               const std::function<uint64_t(int64_t)>& Ptr, std::vector<MapEntity>& Out, IwEntityKeys::Scheme KeyScheme,
                               const PairPacking& Packing)
{
    const auto U32 = [&](int64_t At) { return ExportNaming::At<uint32_t>(Img, At); };
    const uint32_t N = U32(Pairs), Keys = U32(Pairs + 4), Vecs = U32(Pairs + 0xc), PoolSize = U32(Pairs + 0x10);
    const int64_t PairAt = Off(Ptr(Pairs + 0x18)), KeyAt = Off(Ptr(Pairs + 0x20)), VecAt = Off(Ptr(Pairs + 0x30)), Pool = Off(Ptr(Pairs + 0x38));
    if (PairAt < 0 || KeyAt < 0 || N == 0) return;
    bool Open = false;
    for (uint32_t K = 0; K < N; K++)
    {
        const uint32_t Pair = U32(PairAt + K * 4);
        const uint32_t At = Pair & ((1u << Packing.AtBits) - 1), Type = Pair >> 28, Key = (Pair & 0x0FFFFFFFu) >> Packing.KeyShift;
        if (Type == Packing.NewEntity)
        {
            Out.emplace_back();
            Open = true;
            continue;
        }
        if (!Open) Out.emplace_back(), Open = true;
        std::string Name;
        if (Key < Keys)
        {
            const uint64_t Hash = ExportNaming::At<uint64_t>(Img, KeyAt + (int64_t)Key * 8);
            Name = IwEntityKeys::Name(Hash, KeyScheme);
        }
        else
            Name = std::format("key_{}", Key);
        std::string Value;
        if (Type == 0 && Pool >= 0 && At < PoolSize)
            for (int64_t P = Pool + At; P < (int64_t)Img.size() && Img[(size_t)P]; P++) Value.push_back((char)Img[(size_t)P]);
        else if (Type == Packing.Vector && VecAt >= 0 && At < Vecs)
            Value = std::format("{} {} {}", ExportNaming::At<float>(Img, VecAt + At * 12), ExportNaming::At<float>(Img, VecAt + At * 12 + 4),
                                ExportNaming::At<float>(Img, VecAt + At * 12 + 8));
        else
            Value = std::format("type{}:{}", Type, At);
        Out.back().emplace_back(std::move(Name), std::move(Value));
    }
}

std::string IwctxReaders::EntityText(const std::vector<MapEntity>& Entities)
{
    std::string Out;
    for (const auto& E : Entities)
    {
        Out += "{\n";
        for (const auto& [K, V] : E) Out += "\"" + K + "\" \"" + V + "\"\n";
        Out += "}\n";
    }
    return Out;
}

std::string IwctxReaders::EntityText(ByteView Img, int64_t Pairs, const std::function<int64_t(uint64_t)>& Off,
                       const std::function<uint64_t(int64_t)>& Ptr, size_t& Count, IwEntityKeys::Scheme KeyScheme, const PairPacking& Packing)
{
    std::vector<MapEntity> Entities;
    EntityPairs(Img, Pairs, Off, Ptr, Entities, KeyScheme, Packing);
    Count += Entities.size();
    return EntityText(Entities);
}

void IwctxReaders::ExportMapEnts(const DiskGame::Context& C, DiskGame::Totals& T, const std::string& Zone, const std::vector<MapEntity>& Entities)
{
    using DiskGame::Kind;
    auto& Kt = T.Kinds[Kind::MapEnts];
    if (Entities.empty() || !C.Wants(Kind::MapEnts, Zone)) return;
    Kt.Seen++;
    const auto Clean = [](std::string S) {
        for (char& Ch : S)
            if (Ch == '\t' || Ch == '\n' || Ch == '\r') Ch = ' ';
        return S;
    };
    std::string Out;
    size_t Pairs = 0;
    for (size_t E = 0; E < Entities.size(); E++)
        for (const auto& [K, V] : Entities[E])
        {
            Out += std::to_string(E) + "\t" + Clean(K) + "\t" + Clean(V) + "\n";
            Pairs++;
        }
    const std::string Stem = ExportNaming::SafeFileName(Zone);
    const auto File = std::filesystem::path(C.KindDir(Kind::MapEnts)) / (Stem + ".tsv");
    if (!ExportWriters::WriteBytes(File, (const uint8_t*)Out.data(), Out.size()))
    {
        T.Fail(Zone, Kind::MapEnts, Zone, "write failed");
        return;
    }
    Kt.Written++;
    T.Counters["mapents_entities"] += Entities.size();
    T.Counters["mapents_pairs"] += Pairs;
    T.Index(Kind::MapEnts, "", "", "", Zone, Zone, File.string());
}

std::string IwctxReaders::ScriptString32(uint32_t Hash)
{
    std::lock_guard Guard(ScriptStringsLock);
    static std::unordered_map<uint32_t, std::string> Low;
    static size_t From = 0;
    if (From != ScriptStrings.size())
    {
        Low.clear();
        for (const auto& [H, Text] : ScriptStrings) Low.try_emplace((uint32_t)H, Text);
        From = ScriptStrings.size();
    }
    const auto It = Low.find(Hash);
    return It == Low.end() ? std::string() : It->second;
}
decltype(Treyarch::EffectZone::Material) IwctxReaders::SlotMaterials(const MaterialSlots& L, std::function<XMaterial_t(uint64_t Address)> Read,
                                                                     std::function<ByteView()> Zone,
                                                                     std::function<int64_t(uint64_t Address)> Off,
                                                                     std::function<std::string(uint64_t Hash)> Name)
{
    using ExportNaming::At;
    auto Reader = Treyarch::MaterialReader(
        [L, Read, Zone, Off, Name](uint64_t A) {
            XMaterial_t M = Read(A);
            M.Constants.clear();   // (rows of bytes for the material adapters: no floats to write)
            const ByteView Image = Zone();
            const auto In = [&Image](int64_t P, int64_t N) { return P >= 0 && (uint64_t)(P + N) <= Image.size(); };
            const int64_t O = In(Off(A), L.Size) ? Off(A) : -1;
            const int64_t Slots = O < 0 ? -1 : Off(At<uint64_t>(Image, O + L.Slots)), Images = O < 0 ? -1 : Off(At<uint64_t>(Image, O + L.Images));
            const uint8_t SlotCount = O < 0 ? 0 : At<uint8_t>(Image, O + L.SlotCount), ImageCount = O < 0 ? 0 : At<uint8_t>(Image, O + L.ImageCount);
            for (uint8_t K = 0; Slots >= 0 && Images >= 0 && K < SlotCount && In(Slots + K * 2, 2); K++)
            {
                const uint8_t Semantic = At<uint8_t>(Image, Slots + K * 2), Index = At<uint8_t>(Image, Slots + K * 2 + 1);
                if (Index >= ImageCount || !In(Images + Index * 8, 8)) continue;
                const uint64_t V = At<uint64_t>(Image, Images + Index * 8);
                if (!(V >> 63) || Off(V) >= 0) continue;
                const bool Colour = std::find(L.Colour.begin(), L.Colour.end(), Semantic) != L.Colour.end();
                M.Images.emplace_back(Colour ? ImageUsageType::DiffuseMap : ImageUsageType::Unknown, Semantic, 0, Name(V));
            }
            return M;
        },
        Off);
    return [L, Reader](uint64_t A, Treyarch::EffectZone::MaterialInfo& Out) {
        if (!Reader(A, Out)) return false;
        for (auto& I : Out.Images)
            I.Usage = I.Semantic == L.Emissive ? "emissive" : I.Semantic == L.Opacity ? "opacity" : I.Semantic == L.Transmittance ? "transmittance"
                    : I.Semantic == L.Ramp ? "ramp" : I.Usage;
        return true;
    };
}

// ---- xanim (IwctxReaders.h, XAnimLayout)
namespace
{
    // the header's ten bone counts, Modern Warfare's order (the total last)
    enum XAnimCount { NoneRot, Rot2D, Rot3D, Static2D, Static3D, Trans, TransPrecise, TransStatic, TransNone, Total };
    // the first part's section table: data bytes, shorts, ints; random shorts (3 + part) and bytes
    // (7 + part); bone names; u16 frame indices
    enum XAnimSection { DataBytes = 0, DataShorts = 1, DataInts = 2, RandomShorts = 3, RandomBytes = 7, BoneNames = 13, Indices = 15 };
}

std::vector<std::vector<uint8_t>> IwctxReaders::XAnimParts(uint64_t Anim, const XAnimLayout& L)
{
    std::vector<std::vector<uint8_t>> Out;
    const uint8_t Count = Read<uint8_t>(Anim + L.PartCount);
    const uint64_t List = Read<uint64_t>(Anim + L.Parts);
    for (uint32_t K = 0; K < Count && List != 0 && (List >> 48) == 0; K++)
    {
        const uint64_t E = List + (uint64_t)K * 0x18;
        std::vector<uint8_t> Buf;
        if (const uint64_t Data = Read<uint64_t>(E); Data != 0 && (Data >> 48) == 0)
        {
            Buf.resize(Read<uint32_t>(E + 8));
            if (CoDAssets::GameInstance->Read(Buf.data(), Data, Buf.size()) != Buf.size()) Buf.clear();
        }
        else if (CoDAssets::GamePackageCache != nullptr)
        {
            uint32_t Got = 0;
            auto Object = CoDAssets::GamePackageCache->ExtractPackageObject(Read<uint64_t>(E + 8), Got);
            if (Object != nullptr) Buf.assign(Object.get(), Object.get() + Got);
        }
        if (Buf.empty() && K == 0) return {};
        Out.push_back(std::move(Buf));
    }
    return Out;
}

std::unique_ptr<XAnim_t> IwctxReaders::ReadXAnim(const CoDAnim_t* Animation, const XAnimLayout& L, std::string (*BoneName)(uint64_t))
{
    const uint64_t At = Animation->AssetPointer;
    const auto Parts = XAnimParts(At, L);
    if (Parts.empty() || Parts[0].size() < 0xa0) return nullptr;
    auto Anim = std::make_unique<XAnim_t>();
    Anim->AnimationName = Animation->AssetName;
    Anim->FrameCount = Read<uint16_t>(At + L.Frames);
    Anim->FrameRate = Read<float>(At + L.Rate);
    Anim->LoopingAnimation = (Read<uint8_t>(At + L.Flags) & 1) != 0;
    Anim->AdditiveAnimation = Read<uint8_t>(At + L.Type) == 6;
    Anim->TotalBoneCount = Read<uint16_t>(At + L.Counts + Total * 2);
    Anim->ReaderInformationPointer = At;
    Anim->Reader = std::make_unique<CoDXAnimReader>();
    const auto& B = Parts[0];
    int32_t Names = -1;
    std::memcpy(&Names, B.data() + BoneNames * 4, 4);
    for (uint32_t K = 0; K < Anim->TotalBoneCount; K++)
    {
        uint64_t Hash = 0;
        if (Names >= 0 && (size_t)Names + (K + 1) * 8ull <= B.size()) std::memcpy(&Hash, B.data() + Names + K * 8, 8);
        Anim->Reader->BoneNames.push_back(BoneName(Hash));
    }
    if (L.NoteCount >= 0 && L.NoteName != nullptr)
    {
        // each part's records (parts 0 and 1), then merged by time as the game's iterator yields them
        uint32_t Counts = 0;
        std::memcpy(&Counts, B.data() + 22 * 4, 4);
        // a record: {u16 name, u16 parameter offset, f32 time 0..1, u32, u16, u8 flags, u8 parameter size}. A
        // one-shot sound (flags & 4, "AudioOneShot") names its alias by parameter: the k-th (offset / size) of
        // the names no record points at, in the list's order (Black Ops 7, 2026-12-13: all 24 reloads of the
        // hawk, 13 one-shots for 13 such names in its reload_empty). Written AudioOneShot@<alias>. Other
        // events with flags & 4 (AttachLightAtBone, Exposure, WorldEventActivate: Modern Warfare 4's
        // tumen exfil) carry several parameters whose offset / size is a slot of no list known: unsuffixed
        struct Head { uint16_t Index; float Time; int32_t Param; };
        std::vector<Head> Heads[2];
        for (size_t K = 0; K < 2 && K < Parts.size(); K++)
        {
            uint64_t Off = 0;
            std::memcpy(&Off, B.data() + (16 + 2 * K) * 4, 8);
            if (Off == 0xFFFFFFFFull || Parts[K].empty()) continue;
            for (uint32_t J = 0; J < ((Counts >> (8 * K)) & 0xFF); J++)
            {
                const uint64_t Rec = Off + J * 16ull;
                if (Rec + 8 > Parts[K].size()) break;
                uint16_t Index = 0, Offset = 0;
                float Time = 0;
                std::memcpy(&Index, Parts[K].data() + Rec, 2);
                std::memcpy(&Offset, Parts[K].data() + Rec + 2, 2);
                std::memcpy(&Time, Parts[K].data() + Rec + 4, 4);
                int32_t Param = -1;
                if (Rec + 16 <= Parts[K].size() && (Parts[K][Rec + 14] & 4) != 0 && Parts[K][Rec + 15] != 0)
                    Param = Offset / Parts[K][Rec + 15];
                Heads[K].push_back({Index, Time, Param});
            }
        }
        const uint16_t NameCount = Read<uint16_t>(At + L.NoteNameCount);
        const uint64_t NameList = Read<uint64_t>(At + L.NoteNames);
        const auto Name = [&](uint16_t Index) {
            if (Index >= NameCount || NameList == 0) return std::format("note_{}", Index);
            if (L.NoteNameSlots) return L.NoteName(Read<uint32_t>(NameList + Index * 4ull));
            const uint64_t Hash = (uint64_t)Read<uint32_t>(NameList + NameCount * 4ull + Index * 4ull) << 32 | Read<uint32_t>(NameList + Index * 4ull);
            return L.NoteName(Hash);
        };
        std::vector<uint16_t> Unnamed;
        {
            std::vector<bool> Used(NameCount, false);
            for (const auto& H : Heads)
                for (const auto& R : H)
                    if (R.Index < NameCount) Used[R.Index] = true;
            for (uint16_t N = 0; N < NameCount; N++)
                if (!Used[N]) Unnamed.push_back(N);
        }
        for (size_t I = 0, J = 0; I < Heads[0].size() || J < Heads[1].size();)
        {
            const bool Second = J < Heads[1].size() && (I >= Heads[0].size() || Heads[1][J].Time < Heads[0][I].Time);
            const Head& R = Second ? Heads[1][J++] : Heads[0][I++];
            // a notetrack at FLT_MAX (Black Ops 6 has some) is on no frame: the game's iterator
            // yields it last, at no time the animation reaches; it is left out
            if (!(R.Time >= 0.0f && R.Time <= 1.0f)) continue;
            std::string Note = Name(R.Index);
            if (R.Param >= 0 && (size_t)R.Param < Unnamed.size() && Note == "AudioOneShot") Note += "@" + Name(Unnamed[R.Param]);
            Anim->Reader->Notetracks.emplace_back(std::move(Note), (size_t)std::lround(R.Time * (float)Anim->FrameCount));
        }
    }
    const XAnimLayout* Layout = &L;
    Anim->ReaderFunction = [Layout](const std::unique_ptr<XAnim_t>& A, std::unique_ptr<WraithAnim>& R) { LoadXAnim(A, R, *Layout); };
    return Anim;
}

void IwctxReaders::LoadXAnim(const std::unique_ptr<XAnim_t>& Anim, std::unique_ptr<WraithAnim>& Result, const XAnimLayout& L)
{
    const uint64_t At = Anim->ReaderInformationPointer;
    const auto Bufs = XAnimParts(At, L);
    if (Bufs.empty()) return;
    const auto& B0 = Bufs[0];
    const size_t N = Bufs.size();
    uint16_t C[10] = {};
    for (int K = 0; K < 10; K++) C[K] = Read<uint16_t>(At + L.Counts + K * 2);
    const auto Sec = [&](int K) {
        int32_t V = -1;
        std::memcpy(&V, B0.data() + K * 4, 4);
        return V;
    };
    // each part's random data: shorts at section 3 + part; bytes at 7 + part (Black Ops 6's
    // reading: the first part's at 7, the others' at 0)
    std::vector<size_t> Rs(N), Rb(N, 0);
    for (size_t K = 0; K < N; K++)
    {
        Rs[K] = (size_t)Sec(RandomShorts + (int)K);
        if (L.GameRules || K == 0) Rb[K] = (size_t)Sec(RandomBytes + (int)K);
    }
    size_t Pb = (size_t)Sec(DataBytes), Ps = (size_t)Sec(DataShorts), Pi = (size_t)Sec(DataInts), Px = (size_t)Sec(Indices);
    const auto Get = [&](ByteView Buf, size_t& P, auto Zero) {
        decltype(Zero) V = Zero;
        if (P + sizeof(V) <= Buf.size()) std::memcpy(&V, Buf.data() + P, sizeof(V));
        P += sizeof(V);
        return V;
    };
    const bool ByteFrames = Anim->FrameCount < 0x100;
    const auto& Names = Anim->Reader->BoneNames;
    // a table: its last key's index T, then (more than one part) the keys each part holds, then
    // every key's frame: bytes under 0x100 frames, else u16 inline (T under 0x40) or in the indices
    // section (after a coarse lookup table of ((T - 1) >> 8) + 2 shorts)
    std::vector<uint32_t> Frames;
    std::vector<uint32_t> PerBuffer(N);
    const auto Table = [&]() {
        const int16_t T = Get(B0, Ps, (int16_t)0);
        std::fill(PerBuffer.begin(), PerBuffer.end(), 0);
        if (L.GameRules)
        {
            if (N > 1 && T + 1 >= 4)
                for (size_t K = 0; K < N; K++) PerBuffer[K] = (uint32_t)Get(B0, Ps, (int16_t)0);
            else
                PerBuffer[0] = (uint32_t)T + 1;
            if (T >= 0x40 && !ByteFrames && N == 1) Ps += (size_t)(((T - 1) >> 8) + 2) * 2;
        }
        else
        {
            if (T >= 0x40 && !ByteFrames) Ps += (size_t)(((T - 1) >> 8) + 2) * 2;
            if (N > 1)
                for (size_t K = 0; K < N; K++) PerBuffer[K] = (uint32_t)Get(B0, Ps, (int16_t)0);
            else
                PerBuffer[0] = (uint32_t)T + 1;
        }
        Frames.clear();
        for (int J = 0; J <= T; J++)
            Frames.push_back(ByteFrames ? Get(B0, Pb, (uint8_t)0) : T >= 0x40 ? Get(B0, Px, (uint16_t)0) : (uint16_t)Get(B0, Ps, (int16_t)0));
    };
    // translations relative to the bone's rest position (SEAnim "relative"); an additive anim
    // (asset type 6) stays additive (Black Ops 6's reading: always relative)
    if (!L.GameRules || !Anim->AdditiveAnimation) Result->AnimType = WraithAnimationType::Relative;
    constexpr float Q = 0.000030518509f;   // 1 / 32767
    size_t Bone = 0;
    for (; Bone < C[NoneRot] && Bone < Names.size(); Bone++) Result->AddRotationKey(Names[Bone], 0, 0, 0, 0, 1.0f);
    for (int Kind = 0; Kind < 2; Kind++)
    {
        const size_t W = Kind == 0 ? 2 : 4;
        for (size_t E = Bone + (Kind == 0 ? C[Rot2D] : C[Rot3D]); Bone < E && Bone < Names.size(); Bone++)
        {
            Table();
            size_t F = 0;
            for (size_t K = 0; K < N; K++)
                for (uint32_t J = 0; J < PerBuffer[K] && F < Frames.size(); J++, F++)
                {
                    if (Bufs[K].empty()) continue;
                    int16_t V[4] = {};
                    for (size_t X = 0; X < W; X++) V[X] = Get(Bufs[K], Rs[K], (int16_t)0);
                    if (W == 2) Result->AddRotationKey(Names[Bone], Frames[F], 0, 0, V[0] * Q, V[1] * Q);
                    else Result->AddRotationKey(Names[Bone], Frames[F], V[0] * Q, V[1] * Q, V[2] * Q, V[3] * Q);
                }
        }
    }
    for (size_t E = Bone + C[Static2D]; Bone < E && Bone < Names.size(); Bone++)
    {
        const float Z = Get(B0, Ps, (int16_t)0) * Q, Wv = Get(B0, Ps, (int16_t)0) * Q;
        Result->AddRotationKey(Names[Bone], 0, 0, 0, Z, Wv);
    }
    for (size_t E = Bone + C[Static3D]; Bone < E && Bone < Names.size(); Bone++)
    {
        float V[4];
        for (float& X : V) X = Get(B0, Ps, (int16_t)0) * Q;
        Result->AddRotationKey(Names[Bone], 0, V[0], V[1], V[2], V[3]);
    }
    // translations: the bone's index, its table, the minimum and the scale (floats), then per key
    // three bytes (Trans) or u16 (TransPrecise): scale * key + minimum, in float as the game
    for (int Precise = 0; Precise < 2; Precise++)
        for (uint32_t K0 = 0; K0 < (Precise ? C[TransPrecise] : C[Trans]); K0++)
        {
            const uint16_t Index = (uint16_t)Get(B0, Ps, (int16_t)0);
            Table();
            float Min[3], Frame[3];
            for (float& X : Min) X = Get(B0, Pi, 0.0f);
            for (float& X : Frame) X = Get(B0, Pi, 0.0f);
            size_t F = 0;
            for (size_t K = 0; K < N; K++)
                for (uint32_t J = 0; J < PerBuffer[K] && F < Frames.size(); J++, F++)
                {
                    if (Bufs[K].empty()) continue;
                    float V[3];
                    for (int X = 0; X < 3; X++)
                        V[X] = Frame[X] * (Precise ? (float)Get(Bufs[K], Rs[K], (uint16_t)0) : (float)Get(Bufs[K], Rb[K], (uint8_t)0)) + Min[X];
                    if (Index < Names.size()) Result->AddTranslationKey(Names[Index], Frames[F], V[0], V[1], V[2]);
                }
        }
    for (uint32_t K = 0; K < C[TransStatic]; K++)
    {
        float V[3];
        for (float& X : V) X = Get(B0, Pi, 0.0f);
        const uint16_t Index = (uint16_t)Get(B0, Ps, (int16_t)0);
        if (Index < Names.size()) Result->AddTranslationKey(Names[Index], 0, V[0], V[1], V[2]);
    }
    // a bone's keys come part after part: in frame order, as the game looks them up
    if (L.GameRules)
    {
        for (auto& Keys : Result->AnimationRotationKeys)
            std::stable_sort(Keys.second.begin(), Keys.second.end(), [](const auto& A, const auto& B) { return A.Frame < B.Frame; });
        for (auto& Keys : Result->AnimationPositionKeys)
            std::stable_sort(Keys.second.begin(), Keys.second.end(), [](const auto& A, const auto& B) { return A.Frame < B.Frame; });
    }
}
