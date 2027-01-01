#include "stdafx.h"

#include "ExportWriters.h"

#include "Bo3ZoneSounds.h"

#include "ExportNaming.h"
#include "Languages.h"
#include "SABSupport.h"
#include "DBGameFiles.h"
#include "CoDAssetType.h"
#include "BinaryReader.h"
#include "WraithNameIndex.h"
#include "FileSystems.h"
#include "Strings.h"
#include "Sound.h"
#include "KeptSounds.h"
#include "StageClock.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <utility>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    using ExportNaming::Lower;

    // Keeps real subfolders (a bank entry's name is a full relative path, e.g.
    // "amb\alarms\air_raid\...") but strips characters Windows can't put in ONE path component -
    // unlike Bo3ZoneMaterials.cpp's SafeFileName, this must not flatten the separators away.
    std::string SanitizeComponent(std::string S)
    {
        for (auto& C : S)
            if (C == ':' || C == '*' || C == '?' || C == '"' || C == '<' || C == '>' || C == '|')
                C = '_';
        return S;
    }

    struct SabEntry
    {
        std::string Name;   // purged of extensions, e.g. "air_raid_horn_00_l"
        std::string SubDir; // e.g. "amb\alarms\air_raid", as stored
        uint64_t Offset = 0;
        uint32_t Size = 0;
        uint32_t FrameRate = 0;
        uint32_t FrameCount = 0;
        uint8_t Channels = 0;
        uint32_t Key = 0;
        uint32_t Bank = 0;
        std::string Out, Listed;   // its file, and its name in the asset list (the file under the output, no extension)
        bool Again = false;        // a file another entry is written to already
    };

    // how the entries of a scan were named
    struct Naming
    {
        size_t Bank = 0, Aliases = 0, Index = 0, Unnamed = 0;
    };

    uint32_t FrameRateForIndex(uint8_t Index)
    {
        // Same table SABSupport::HandleSABv15 uses.
        switch (Index)
        {
        case 0: return 8000;
        case 1: return 12000;
        case 2: return 16000;
        case 3: return 24000;
        case 4: return 32000;
        case 5: return 44100;
        case 6: return 48000;
        case 7: return 96000;
        case 8: return 192000;
        default: return 0;
        }
    }

    // Local reproduction of SABSupport::HandleSABv15's header/name-table/entry scan, not
    // SABSupport::ParseSAB itself (see Bo3ZoneSounds.h).
    bool ScanSabV15(const std::string& BankPath, std::vector<SabEntry>& Out, std::string& Reason,
                    const std::function<const std::string*(uint32_t, bool)>& NameOf, Naming& Named)
    {
        const StageClock::Stage Timed("bank tables");
        BinaryReader Reader;
        if (!Reader.Open(BankPath))
        {
            Reason = "cannot open bank";
            return false;
        }

        // Per-file zm_genesis Salsa20 decrypt, the path ParseSAB/LoadSound use.
        SABSupport::HandleSABEncryption(Reader, BankPath);

        const auto Header = Reader.Read<SABFileHeader>();

        if (Header.Magic != 0x23585532)
        {
            Reason = "not a SAB file";
            return false;
        }
        if (Header.Version != 0xF)
        {
            Reason = "unexpected SAB version (not BO3/v15)";
            return false;
        }
        if (Header.EntriesCount > 5000000)
        {
            Reason = "implausible entries count";
            return false;
        }

        Reader.SetPosition(0x250);
        const auto NameTableOffset = Reader.Read<uint64_t>();
        const bool HasNames = (NameTableOffset > 0) && (Reader.Read<uint64_t>(NameTableOffset) != 0);

        std::vector<std::string> Names;
        WraithNameIndex NameIndex;
        if (!HasNames)
        {
            NameIndex.LoadIndex((std::filesystem::path(FileSystems::GetApplicationPath()) / "package_index\\bo3_sab.wni").string());
        }
        else
        {
            Names.reserve(Header.EntriesCount);
            Reader.SetPosition(NameTableOffset);
            for (uint32_t i = 0; i < Header.EntriesCount; i++)
            {
                auto Name = Reader.ReadNullTerminatedString();
                const auto AdvanceBy = ((size_t)Header.SizeOfNameEntry * 2) - (Name.size() + 1);
                Names.push_back(std::move(Name));
                Reader.Advance(AdvanceBy);
            }
        }

        Reader.SetPosition(Header.EntryTableOffset);
        Out.reserve(Header.EntriesCount);

        for (uint32_t i = 0; i < Header.EntriesCount; i++)
        {
            const auto Entry = Reader.Read<SABv15Entry>();

            if (Entry.Size == 0)
            {
                continue; // nothing to export
            }

            // the bank's own name, the alias file spec of that key (NameOf's first tables), the name
            // index (package_index\bo3_sab.wni: English and Russian only), NameOf's last table, else the key
            std::string EntryName;
            const std::string* Spec = nullptr;
            if (HasNames && i < Names.size())
            {
                EntryName = Names[i];
                Named.Bank++;
            }
            else if (NameOf && (Spec = NameOf(Entry.Key, false)) != nullptr)
            {
                EntryName = *Spec;
                Named.Aliases++;
            }
            else if (NameIndex.NameDatabase.find(Entry.Key) != NameIndex.NameDatabase.end())
            {
                EntryName = NameIndex.NameDatabase.at(Entry.Key);
                Named.Index++;
            }
            else if (NameOf && (Spec = NameOf(Entry.Key, true)) != nullptr)
            {
                EntryName = *Spec;
                Named.Aliases++;
            }
            else
            {
                EntryName = std::format("_{:x}", Entry.Key);
                Named.Unnamed++;
            }

            SabEntry E;
            E.Name = FileSystems::GetFileNamePurgeExtensions(EntryName);
            E.SubDir = FileSystems::GetDirectoryName(EntryName);
            E.Offset = Entry.Offset;
            E.Size = Entry.Size;
            E.FrameRate = FrameRateForIndex(Entry.FrameRateIndex);
            E.FrameCount = Entry.FrameCount;
            E.Channels = Entry.ChannelCount;
            E.Key = Entry.Key;
            Out.push_back(std::move(E));
        }

        return true;
    }

    // The entries of a zone's banks, each with the file it is written to
    struct BankEntries
    {
        std::vector<SabEntry> Entries;   // in bank order, those the filter keeps
        Naming Named;
        std::string Failures;
        size_t Candidates = 0, Matched = 0, DedupSkipped = 0, Collisions = 0;
        SoundsByName ByName;
        size_t Bytes = 0;
    };

    std::shared_ptr<BankEntries> ReadBanks(const std::vector<fs::path>& Banks, const std::string& OutDir, const std::string& OutExt,
                                           const ExportNaming::NameFilter& Filter, const std::function<const std::string*(uint32_t, bool)>& NameOf, bool ToFind)
    {
        auto Out = std::make_shared<BankEntries>();
        // de-dup across banks for this zone (plain + .p variant, etc.): each path (without case) to the
        // key and size written there. Another key of the same size is the same sound under a second
        // spec (fire_fall_00 twice in zm_common.all.sabl); of another size, another sound, kept under
        // its key
        std::map<std::string, std::pair<uint32_t, uint32_t>> WrittenPaths;
        for (size_t B = 0; B < Banks.size(); B++)
        {
            const auto& Bank = Banks[B];
            std::vector<SabEntry> Entries;
            std::string ScanReason;
            if (!ScanSabV15(Bank.string(), Entries, ScanReason, NameOf, Out->Named))
            {
                Out->Failures += "bank_failed=" + Bank.filename().string() + " reason=" + ScanReason + "\n";
                continue;
            }
            const StageClock::Stage Timed("bank tables: files");

            // Immediate parent folder name = this bank's locale ("all"/"en"/...).
            const auto LocaleDirName = Bank.parent_path().filename().string();

            for (auto& E : Entries)
            {
                Out->Candidates++;
                if (!Filter.Matches(E.Name)) continue;
                Out->Matched++;

                fs::path OutPath = fs::path(OutDir);
                if (!LocaleDirName.empty()) OutPath /= SanitizeComponent(LocaleDirName);
                bool First = true;
                for (const auto& Part : Strings::SplitString(E.SubDir, '\\', true))
                {
                    for (const auto& Part2 : Strings::SplitString(Part, '/', true))
                    {
                        // a language's name starts with its folder ("fr\vox\..." in snd\fr): once
                        if (std::exchange(First, false) && !LocaleDirName.empty() && Lower(Part2) == Lower(LocaleDirName)) continue;
                        OutPath /= SanitizeComponent(Part2);
                    }
                }
                E.Bank = (uint32_t)B;
                E.Out = (OutPath / (SanitizeComponent(E.Name) + OutExt)).string();
                if (const auto Taken = WrittenPaths.find(Lower(E.Out));
                    Taken != WrittenPaths.end() && Taken->second.first != E.Key && Taken->second.second != E.Size)
                {
                    E.Out = (OutPath / std::format("{}_{:x}{}", SanitizeComponent(E.Name), E.Key, OutExt)).string();
                    Out->Collisions++;
                }
                E.Again = !WrittenPaths.emplace(Lower(E.Out), std::make_pair(E.Key, E.Size)).second;
                if (E.Again) Out->DedupSkipped++;
                E.Listed = fs::path(E.Out).lexically_relative(OutDir).replace_extension().string();
                if (ToFind && !E.Again)
                {
                    Out->ByName.Add((uint32_t)Out->Entries.size(), E.Listed);
                    Out->ByName.Add((uint32_t)Out->Entries.size(), E.Name);
                }
                Out->Bytes += sizeof(E) + E.Name.capacity() + E.SubDir.capacity() + E.Out.capacity() + E.Listed.capacity();
                Out->Entries.push_back(std::move(E));
            }
        }
        Out->ByName.Ready();
        Out->Bytes += Out->ByName.Bytes();
        return Out;
    }
}

std::string Bo3SoundFormat(const std::string& AudioFormat)
{
    const std::string F = Strings::ToUpper(AudioFormat);
    return F == "WAV" || F == "FLAC" || F == "OPUS" ? F : ExportWriters::SoundFormatSetting();
}

size_t Bo3ExportZoneSounds(const std::string& FastFilePath, const std::string& OutDir,
                            const std::string& NameFilter, const std::string& AudioFormat,
                            std::string& Report, std::unordered_map<uint32_t, std::string>* WrittenKeys,
                            const std::function<void(const DiskGame::SoundHeader&)>& Headers,
                            const std::function<const std::string*(uint32_t, bool)>& NameOf,
                            const std::function<bool(const std::string&)>& Picked, const DiskGame::Selection* Only,
                            const std::function<bool()>& NamesSettled)
{
    const fs::path ZoneFile(FastFilePath);
    const std::string ZoneStem = ZoneFile.stem().string();
    const fs::path SoundRoot = ZoneFile.parent_path() / "snd";

    std::error_code Ec;
    if (!fs::is_directory(SoundRoot, Ec))
    {
        Report = "result=ok\nbanks=0\nsounds_exported=0\nreason=no zone/snd directory\n";
        return 0;
    }

    // Locale subfolders ("all", "en", ...) plus the root itself - same shape
    // GameBlackOps3::LoadAssets' own disk scan uses; a language the run does not export left out
    // (Languages::Scope)
    std::vector<fs::path> LocaleDirs{ SoundRoot };
    for (const auto& Sub : fs::directory_iterator(SoundRoot, Ec))
    {
        if (!Ec && Sub.is_directory(Ec) && Languages::Scope::Current().WantsSpelling(Sub.path().filename().string()))
            LocaleDirs.push_back(Sub.path());
    }

    // Every bank whose stem matches the zone (case-insensitive), across every locale dir, BOTH
    // extensions (.sabl and .sabs).
    std::vector<fs::path> Banks;
    const std::string StemLowerDot = Lower(ZoneStem) + ".";
    for (const auto& Dir : LocaleDirs)
    {
        for (const auto& Entry : fs::directory_iterator(Dir, Ec))
        {
            if (Ec || !Entry.is_regular_file(Ec)) continue;
            const auto Ext = Lower(Entry.path().extension().string());
            if (Ext != ".sabl" && Ext != ".sabs") continue;

            const auto NameLower = Lower(Entry.path().filename().string());
            if (NameLower.rfind(StemLowerDot, 0) != 0) continue; // e.g. avoid "..._2"'s banks

            Banks.push_back(Entry.path());
        }
    }
    std::sort(Banks.begin(), Banks.end());

    if (Banks.empty())
    {
        Report = "result=ok\nbanks=0\nsounds_exported=0\n";
        return 0;
    }

    const ExportNaming::NameFilter Filter(NameFilter);

    // the bank entries are FLAC files: kept under FLAC, decoded to WAV, encoded to Opus
    const std::string Format = Bo3SoundFormat(AudioFormat);
    const std::string OutExt = ExportWriters::SoundExtension(Format, ".flac");

    if (!Headers) fs::create_directories(OutDir, Ec);

    // a few sounds asked (previews): what the banks of the last zones hold, kept read and named
    static KeptFew<BankEntries> Kept(3, 128u << 20);
    std::shared_ptr<const BankEntries> Read;
    std::vector<uint32_t> Asked;   // what Only may name, when it is looked up
    bool Few = false;
    if (Only != nullptr && NameFilter.empty())
    {
        std::vector<std::string> Files{ FastFilePath };
        for (const auto& Bank : Banks) Files.push_back(Bank.string());
        const std::string Key = FilesKey(Files) + OutDir + '|' + OutExt;
        Read = Kept.Get(Key);
        if (!Read)
        {
            auto Now = ReadBanks(Banks, OutDir, OutExt, Filter, NameOf, true);
            // (not while names are still gathered: the next one may know more of them)
            if (Now->Failures.empty() && (!NamesSettled || NamesSettled())) Kept.Put(Key, Now, Now->Bytes);
            Read = std::move(Now);
        }
        // (every entry when each one's file is asked for: the alias CSV's)
        Few = WrittenKeys == nullptr && Read->ByName.Find(*Only, Asked);
    }
    else Read = ReadBanks(Banks, OutDir, OutExt, Filter, NameOf, false);

    size_t Written = 0, WriteFailed = 0, DecodeFailed = 0;
    // the entries read here in bank order, decoded and written by the sink's pool; Written,
    // WriteFailed and WrittenKeys under its lock
    ExportWriters::SoundSink Sink(Format);
    const auto Remember = [&WrittenKeys, &OutDir](auto Key, const std::string& Path) {
        if (WrittenKeys && Key != 0)
        {
            std::string Rel = fs::path(Path).lexically_relative(OutDir).string();
            std::replace(Rel.begin(), Rel.end(), '/', '\\');
            WrittenKeys->emplace(Key, std::move(Rel));
        }
    };

    for (size_t I = 0; I < (Few ? Asked.size() : Read->Entries.size()); I++)
    {
        const SabEntry& E = Read->Entries[Few ? Asked[I] : I];
        const fs::path& Bank = Banks[E.Bank];
        const std::string& OutPathStr = E.Out;
        const fs::path OutPath(OutPathStr);
        if (E.Again)
        {
            Sink.Locked([&] { Remember(E.Key, OutPathStr); });
            continue;
        }
        const std::string& Listed = E.Listed;
        if (Picked && !Picked(Listed) && !Picked(E.Name)) continue;

        if (Headers)
        {
            // a dry run: the entry as its bank header says (a whole FLAC file)
            DiskGame::SoundHeader H;
            H.Name = Listed;
            H.Is = DiskGame::SoundHeader::Form::Flac;
            H.Stored = E.Size;
            H.Rate = E.FrameRate, H.Channels = E.Channels, H.Frames = E.FrameCount;
            Headers(H);
            Sink.Locked([&] { Written++; });
            continue;
        }
        std::error_code MkEc;
        fs::create_directories(OutPath.parent_path(), MkEc);

        CoDSound_t Local;
        Local.AssetName = E.Name;
        Local.FullPath = E.SubDir;
        Local.BankFile = Bank.string();
        Local.AssetPointer = E.Offset;
        Local.AssetSize = E.Size;
        Local.FrameRate = E.FrameRate;
        Local.FrameCount = E.FrameCount;
        Local.ChannelsCount = E.Channels;
        // Every v15 entry is already a complete, standalone FLAC file.
        Local.DataType = SoundDataTypes::FLAC_WithHeader;

        auto Decoded = SABSupport::LoadSound(&Local);
        if (Decoded == nullptr || Decoded->DataBuffer == nullptr || Decoded->DataSize == 0)
        {
            DecodeFailed++;
            continue;
        }

        const auto Source = ExportWriters::SourceOf(*Decoded);
        Sink.Write(Source, OutPath,
                   [&Written, &WriteFailed, &Remember, Key = E.Key, OutPathStr = OutPathStr](bool Ok, const std::string&, const std::string&) {
                       if (Ok)
                       {
                           Written++;
                           Remember(Key, OutPathStr);
                       }
                       else WriteFailed++;
                   },
                   std::shared_ptr<const XSound>(std::move(Decoded)));
    }
    Sink.Finish();

    Report = std::format(
        "result=ok\nbanks={}\ncandidates={}\nmatched={}\nsounds_exported={}\n"
        "decode_failed={}\nwrite_failed={}\ndedup_skipped={}\nnamed_by_bank={}\nnamed_by_aliases={}\n"
        "named_by_index={}\nunnamed={}\nname_collisions={}\n",
        Banks.size(), Read->Candidates, Read->Matched, Written, DecodeFailed, WriteFailed, Read->DedupSkipped, Read->Named.Bank, Read->Named.Aliases,
        Read->Named.Index, Read->Named.Unnamed, Read->Collisions);
    Report += Read->Failures;

    return Written;
}
