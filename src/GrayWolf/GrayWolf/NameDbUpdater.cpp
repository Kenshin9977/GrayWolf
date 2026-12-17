#include "stdafx.h"

#include "NameDbUpdater.h"

#include "WebClient.h"
#include "WraithNameIndex.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <unordered_map>
#include <vector>

namespace NameDbUpdater
{
    struct Mapping
    {
        const char* CsvName; // file stem under csv/ in the repo, no extension
        const char* WniName; // file stem this codebase's LoadIndex calls already expect
    };

    // Only the CSVs cross-checked against a WraithNameIndex::LoadIndex call: the names follow no
    // pattern ("_v2" suffix vs. "v2_" prefix, "fnv1a_string" vs. "fnv1a_strings").
    static const Mapping Mappings[] =
    {
        { "fnv1a_xanims",           "fnv1a_xanims" },
        { "fnv1a_ximages",          "fnv1a_ximages" },
        { "fnv1a_xmaterials",       "fnv1a_xmaterials" },
        { "fnv1a_xmodels",          "fnv1a_xmodels" },
        { "fnv1a_xsounds",          "fnv1a_xsounds" },
        { "fnv1a_bones",            "fnv1a_bones" },
        { "fnv1a_strings",          "fnv1a_string" },
        { "fnv1a_xanims_v2",        "fnv1a_v2_xanims" },
        { "fnv1a_ximages_v2",       "fnv1a_v2_ximages" },
        { "fnv1a_xmaterials_v2",    "fnv1a_v2_xmaterials" },
        { "fnv1a_xsounds_v2",       "fnv1a_v2_xsounds" },
        { "fnv1a_bones_v2",         "fnv1a_v2_bones" },
        { "fnv1a_animpkgs_v2",      "fnv1a_v2_animpkgs" },
        { "bo2_ipak",               "bo2_ipak" },
        { "bo2_sab",                "bo2_sab" },
        { "bo3_sab",                "bo3_sab" },
    };

    // "d4f6818e,diffuseFilter0\n..." - one entry per line, no header row, hash in hex without a
    // leading "0x".
    static size_t ParseCsvInto(const uint8_t* Data, size_t Size, WraithNameIndex& Index)
    {
        size_t Entries = 0;
        size_t LineStart = 0;

        for (size_t i = 0; i <= Size; i++)
        {
            if (i == Size || Data[i] == '\n')
            {
                size_t LineEnd = i;
                // Trim a trailing \r (the repo's CSVs may be CRLF)
                if (LineEnd > LineStart && Data[LineEnd - 1] == '\r')
                    LineEnd--;

                if (LineEnd > LineStart)
                {
                    size_t Comma = std::string::npos;
                    for (size_t j = LineStart; j < LineEnd; j++)
                    {
                        if (Data[j] == ',') { Comma = j; break; }
                    }

                    if (Comma != std::string::npos && Comma + 1 < LineEnd)
                    {
                        std::string HashHex((const char*)Data + LineStart, Comma - LineStart);
                        std::string Name((const char*)Data + Comma + 1, LineEnd - Comma - 1);

                        auto Hash = std::strtoull(HashHex.c_str(), nullptr, 16);
                        if (Hash != 0 && !Name.empty())
                        {
                            Index.NameDatabase[Hash] = Name;
                            Entries++;
                        }
                    }
                }

                LineStart = i + 1;
            }
        }

        return Entries;
    }

    // The names a .wni already holds, whole 64-bit keys: a CSV is merged over them (its name wins
    // for a hash both give), so the names of a hand-made base package are kept
    static WraithNameIndex Existing(const std::string& WniPath)
    {
        WraithNameIndex Index;
        Index.LoadIndex(WniPath, ~0ull);
        return Index;
    }

    FileResult ConvertLocalCsv(const std::string& CsvPath, const std::string& WniName,
                              const std::string& OutputDir)
    {
        std::error_code Ec;
        FileResult Result;
        Result.WniName = WniName;

        if (!std::filesystem::is_directory(OutputDir, Ec))
        {
            std::filesystem::create_directories(OutputDir, Ec);
        }

        std::ifstream In(CsvPath, std::ios::binary | std::ios::ate);
        if (!In)
        {
            Result.Error = "could not open " + CsvPath;
            return Result;
        }
        const auto Size = (size_t)In.tellg();
        In.seekg(0);
        std::vector<uint8_t> Data(Size);
        In.read((char*)Data.data(), (std::streamsize)Size);
        if (!In)
        {
            Result.Error = "short read on " + CsvPath;
            return Result;
        }
        Result.Downloaded = true;  // "acquired", same meaning Update's own field carries

        const auto WniPath = (std::filesystem::path(OutputDir) / (WniName + std::string(".wni"))).string();
        WraithNameIndex Index = Existing(WniPath);
        Result.Entries = ParseCsvInto(Data.data(), Data.size(), Index);
        if (Result.Entries == 0)
        {
            Result.Error = "no entries parsed";
            return Result;
        }

        Index.SaveIndex(WniPath);
        Result.Converted = std::filesystem::is_regular_file(WniPath, Ec);
        if (!Result.Converted)
        {
            Result.Error = "failed to write .wni";
        }

        return Result;
    }

    std::vector<FileResult> Update(const std::string& OutputDir)
    {
        std::error_code Ec;
        std::vector<FileResult> Results;

        if (!std::filesystem::is_directory(OutputDir, Ec))
        {
            std::filesystem::create_directories(OutputDir, Ec);
        }

        WebClient Client;
        Client.SetTimeout(60000);

        for (const auto& Map : Mappings)
        {
            FileResult Result;
            Result.WniName = Map.WniName;

            const auto Url = std::format(
                "https://raw.githubusercontent.com/echo000/cod-name-db/main/csv/{}.csv", Map.CsvName);

            auto Data = Client.DownloadData(Url);
            if (!Data || Data->empty())
            {
                Result.Error = "download failed";
                Results.push_back(Result);
                continue;
            }
            Result.Downloaded = true;

            const auto WniPath = (std::filesystem::path(OutputDir) / (Map.WniName + std::string(".wni"))).string();
            WraithNameIndex Index = Existing(WniPath);
            Result.Entries = ParseCsvInto(Data->data(), Data->size(), Index);

            if (Result.Entries == 0)
            {
                Result.Error = "no entries parsed";
                Results.push_back(Result);
                continue;
            }

            Index.SaveIndex(WniPath);
            Result.Converted = std::filesystem::is_regular_file(WniPath, Ec);
            if (!Result.Converted)
            {
                Result.Error = "failed to write .wni";
            }

            Results.push_back(Result);
        }

        return Results;
    }

    namespace
    {
        constexpr uint64_t TreyarchBasis = 0xCBF29CE484222325ull, IwBasis = 0x47F5817A5EF961BAull;
        constexpr uint64_t Mask63 = 0x7FFFFFFFFFFFFFFFull, Mask60 = 0x0FFFFFFFFFFFFFFFull;

        // the repository's game tags (its docs/MODERN_CAPTURES.md): the IW-offset games, else Treyarch's
        enum class Family { Unknown, Treyarch, Iw };
        Family FamilyOf(const std::string& Game)
        {
            if (Game == "blkops04" || Game == "blkopscw") return Family::Treyarch;
            if (Game == "modwar22" || Game == "yamyamok" || Game == "blackop6" || Game == "blackop7" || Game == "modwar7") return Family::Iw;
            return Family::Unknown;
        }

        uint64_t Fnv1a(uint64_t Basis, const std::string& Name)
        {
            uint64_t H = Basis;
            for (const unsigned char C : Name) H = (H ^ (unsigned char)std::tolower(C)) * 0x100000001B3ull;
            return H;
        }

        // the name's hash under one family's rule (docs/HASHES.md: the IW games' sound aliases hash
        // from Treyarch's basis, kept whole), when it gives Key whole or masked
        bool Verifies(Family F, const std::string& Type, uint64_t Key, const std::string& Name, uint64_t& Out)
        {
            const uint64_t H = Fnv1a(F == Family::Iw && Type != "sound_alias" ? IwBasis : TreyarchBasis, Name);
            if (Key != H && Key != (H & Mask63) && Key != (H & Mask60)) return false;
            Out = H & Mask63;
            return true;
        }

        std::string Lower(std::string S)
        {
            std::transform(S.begin(), S.end(), S.begin(), [](unsigned char C) { return (char)std::tolower(C); });
            return S;
        }

        // the .txt files of a folder, sorted
        std::vector<std::filesystem::path> TextFiles(const std::filesystem::path& Dir)
        {
            std::vector<std::filesystem::path> Out;
            std::error_code Ec;
            for (auto It = std::filesystem::directory_iterator(Dir, Ec); !Ec && It != std::filesystem::directory_iterator(); It.increment(Ec))
                if (It->is_regular_file(Ec) && It->path().extension() == ".txt") Out.push_back(It->path());
            std::sort(Out.begin(), Out.end());
            return Out;
        }

        std::vector<std::filesystem::path> Folders(const std::filesystem::path& Dir)
        {
            std::vector<std::filesystem::path> Out;
            std::error_code Ec;
            for (auto It = std::filesystem::directory_iterator(Dir, Ec); !Ec && It != std::filesystem::directory_iterator(); It.increment(Ec))
                if (It->is_directory(Ec)) Out.push_back(It->path());
            std::sort(Out.begin(), Out.end());
            return Out;
        }
    }

    bool HashSlingerVerifies(const std::string& Game, const std::string& Type, uint64_t Key, const std::string& Name, uint64_t& Out, bool& Iw)
    {
        const Family F = FamilyOf(Game);
        if (F == Family::Unknown || !Verifies(F, Type, Key, Name, Out)) return false;
        Iw = F == Family::Iw;
        return true;
    }

    HashSlingerResult ImportHashSlinger(const std::string& Checkout, const std::string& OutputDir)
    {
        namespace fs = std::filesystem;
        HashSlingerResult R;
        const fs::path Root(Checkout);
        std::error_code Ec;
        if (!fs::is_directory(Root / "all_names", Ec) && !fs::is_directory(Root / "submissions", Ec))
        {
            R.Error = "no all_names or submissions folder in " + Checkout;
            return R;
        }

        // (game tag or "" for a submission naming none, type, file): the curated lists first
        struct Source { std::string Game, Type; fs::path File; };
        std::vector<Source> Sources;
        for (const fs::path& G : Folders(Root / "all_names"))
            for (const fs::path& F : TextFiles(G)) Sources.push_back({ Lower(G.filename().string()), F.stem().string(), F });
        for (const fs::path& S : Folders(Root / "submissions"))
        {
            // <who>[_<GAME>]_<stamp>: the tag is one of the parts (a name may hold '_' too)
            std::string Game;
            const std::string Folder = S.filename().string();
            for (size_t At = 0; At <= Folder.size();)
            {
                const size_t End = std::min(Folder.find('_', At), Folder.size());
                const std::string Part = Lower(Folder.substr(At, End - At));
                if (FamilyOf(Part) != Family::Unknown) Game = Part;
                At = End + 1;
            }
            for (const fs::path& F : TextFiles(S))
            {
                // <type>_<stamp>.txt
                const std::string Stem = F.stem().string();
                const size_t Cut = Stem.rfind('_');
                Sources.push_back({ Game, Cut == std::string::npos ? Stem : Stem.substr(0, Cut), F });
            }
        }

        std::unordered_map<uint64_t, std::string> Names[2];   // Treyarch, IW: first name kept
        std::map<std::pair<std::string, std::string>, std::pair<size_t, size_t>> Counts;
        for (const Source& S : Sources)
        {
            std::ifstream In(S.File, std::ios::binary);
            if (!In) continue;
            R.Files++;
            std::string Line;
            while (std::getline(In, Line))
            {
                if (!Line.empty() && Line.back() == '\r') Line.pop_back();
                const size_t Comma = Line.find(',');
                if (Comma == std::string::npos || Comma == 0 || Comma + 1 >= Line.size()) continue;
                uint64_t Key = 0;
                const auto [P, Err] = std::from_chars(Line.data(), Line.data() + Comma, Key, 16);
                if (Err != std::errc() || P != Line.data() + Comma || Key == 0) continue;
                const std::string Name = Line.substr(Comma + 1);
                R.Rows++;
                bool Kept = false;
                for (const Family F : { Family::Treyarch, Family::Iw })
                {
                    if (!S.Game.empty() && FamilyOf(S.Game) != F) continue;
                    uint64_t H = 0;
                    if (!Verifies(F, S.Type, Key, Name, H)) continue;
                    Names[F == Family::Iw].try_emplace(H, Name);
                    Kept = true;
                }
                auto& C = Counts[{ S.Game.empty() ? "untagged" : S.Game, S.Type }];
                C.first++;
                if (Kept) C.second++;
                else if (R.Rejected++ < 20)
                    R.Rejects.push_back(std::format("{} {} {}", fs::relative(S.File, Root, Ec).generic_string(), Line.substr(0, Comma), Name));
            }
        }
        for (const auto& [K, V] : Counts) R.Counts.push_back(std::format("{} {} {} {}", K.first, K.second, V.first, V.second));
        R.Treyarch = Names[0].size(), R.Iw = Names[1].size();
        if (R.Treyarch + R.Iw == 0)
        {
            R.Error = "no row hashes to its key";
            return R;
        }

        fs::create_directories(OutputDir, Ec);
        for (int I = 0; I < 2; I++)
        {
            WraithNameIndex Index;
            for (auto& [K, V] : Names[I]) Index.NameDatabase.insert_or_assign(K, std::move(V));
            const fs::path Out = fs::path(OutputDir) / (I ? HashSlingerIw : HashSlingerTreyarch);
            Index.SaveIndex(Out.string());
            if (!fs::is_regular_file(Out, Ec))
            {
                R.Error = "failed to write " + Out.string();
                return R;
            }
        }
        R.Converted = true;
        return R;
    }
}
