#include "stdafx.h"

#include "Games/Common/StringCipher.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>

struct StringCipher::Table
{
    struct Pair
    {
        uint8_t R = 0, K = 0;
        bool Guessed = false;   // a table rebuilt from the zones: no checked string proves it (R's bit 3 in the file)
    };
    std::array<std::vector<int>, 0x40> Select;   // by id - 0x80: the cipher per b1, -1 none
    std::vector<std::vector<Pair>> Ciphers;      // per position
    bool Loaded = false;
    std::string Error;
};

namespace
{
    using Table = StringCipher::Table;

    int Hex(char C) { return C >= '0' && C <= '9' ? C - '0' : C >= 'a' && C <= 'f' ? C - 'a' + 10 : C >= 'A' && C <= 'F' ? C - 'A' + 10 : -1; }

    // a table in strings.cipher.txt's format, from In (Path: what it is, for an error)
    bool Read(std::istream& In, const std::string& Path, Table& T)
    {
        std::string Line;
        while (std::getline(In, Line))
        {
            std::istringstream L(Line);
            std::string Word;
            if (!(L >> Word) || Word[0] == '#') continue;
            if (Word == "select")
            {
                std::string Id;
                L >> Id;
                const unsigned long V = std::stoul(Id, nullptr, 16);
                if (V < 0x80 || V > 0xBF) continue;
                auto& Row = T.Select[V - 0x80];
                int N = 0;
                while (L >> N) Row.push_back(N);
            }
            else if (Word == "cipher")
            {
                size_t N = 0;
                std::string Pairs;
                L >> N >> Pairs;
                if (N != T.Ciphers.size() || Pairs.size() % 3 != 0)
                {
                    T.Error = Path + ": cipher " + std::to_string(N) + " malformed";
                    return false;
                }
                std::vector<Table::Pair> C(Pairs.size() / 3);
                for (size_t I = 0; I < C.size(); I++)
                {
                    const int R = Hex(Pairs[I * 3]), K1 = Hex(Pairs[I * 3 + 1]), K2 = Hex(Pairs[I * 3 + 2]);
                    if (R < 0 || K1 < 0 || K2 < 0)
                    {
                        T.Error = Path + ": cipher " + std::to_string(N) + " malformed";
                        return false;
                    }
                    C[I] = { (uint8_t)(R & 7), (uint8_t)(K1 * 16 + K2), (R & 8) != 0 };
                }
                T.Ciphers.push_back(std::move(C));
            }
        }
        for (const auto& Row : T.Select)
            for (const int N : Row)
                if (N >= (int)T.Ciphers.size())
                {
                    T.Error = Path + ": a select names cipher " + std::to_string(N) + ", the table has " + std::to_string(T.Ciphers.size());
                    return false;
                }
        return true;
    }

    bool ReadPath(const std::string& Path, Table& T)
    {
        std::ifstream In(Path);
        if (!In)
        {
            T.Error = "cannot open " + Path;
            return false;
        }
        return Read(In, Path, T);
    }
}

namespace
{
    std::mutex Lock;
    std::map<std::string, std::unique_ptr<Table>> Tables;                 // the profiles' own (from the exe)
    std::map<std::string, std::shared_ptr<const Table>> FetchedTables;    // the install's build's, published (DiskGame.Cipher.cpp)
    std::map<std::string, std::shared_ptr<const Table>> RebuiltTables;    // from the install's zones (DiskGame.Cipher.cpp)

    // the profile's own table, read once; GRAYWOLF_NO_STRING_CIPHER=1: as on a machine without
    // them (they are not shipped), for the regress's checks of what a user gets
    const Table& Own(const std::string& Dir)
    {
        auto& T = Tables[Dir];
        if (T == nullptr)
        {
            T = std::make_unique<Table>();
            if (GetEnvironmentVariableA("GRAYWOLF_NO_STRING_CIPHER", nullptr, 0) != 0) T->Error = "GRAYWOLF_NO_STRING_CIPHER";
            else T->Loaded = ReadPath((std::filesystem::path(Dir) / "strings.cipher.txt").string(), *T);
        }
        return *T;
    }

    const Table* In(const std::map<std::string, std::shared_ptr<const Table>>& Slots, const std::string& Dir)
    {
        const auto It = Slots.find(Dir);
        return It != Slots.end() ? It->second.get() : nullptr;
    }

    // (a table replaced is kept: a reader may hold what Load gave it)
    void Put(std::map<std::string, std::shared_ptr<const Table>>& Slots, const std::string& Dir, std::shared_ptr<const Table> T)
    {
        static std::vector<std::shared_ptr<const Table>> Replaced;
        auto& Slot = Slots[Dir];
        if (Slot) Replaced.push_back(std::move(Slot));
        Slot = std::move(T);
    }
}

const StringCipher::Table* StringCipher::Load(const std::string& Dir, std::string& Error)
{
    std::lock_guard<std::mutex> Guard(Lock);
    const Table& T = Own(Dir);
    if (T.Loaded) return &T;
    if (const Table* F = In(FetchedTables, Dir)) return F;
    if (const Table* R = In(RebuiltTables, Dir)) return R;
    Error = T.Error;
    return nullptr;
}

bool StringCipher::HasOwn(const std::string& Dir)
{
    std::lock_guard<std::mutex> Guard(Lock);
    return Own(Dir).Loaded;
}

bool StringCipher::Exact(const std::string& Dir)
{
    std::lock_guard<std::mutex> Guard(Lock);
    return Own(Dir).Loaded || In(FetchedTables, Dir) != nullptr;
}

std::shared_ptr<const StringCipher::Table> StringCipher::ReadFile(const std::string& Path, std::string& Error)
{
    auto T = std::make_shared<Table>();
    T->Loaded = ReadPath(Path, *T);
    Error = T->Error;
    return T->Loaded ? std::shared_ptr<const Table>(std::move(T)) : nullptr;
}

std::shared_ptr<const StringCipher::Table> StringCipher::ReadText(const std::string& Text, const std::string& What, std::string& Error)
{
    auto T = std::make_shared<Table>();
    std::istringstream In(Text);
    T->Loaded = Read(In, What, *T);
    Error = T->Error;
    return T->Loaded ? std::shared_ptr<const Table>(std::move(T)) : nullptr;
}

void StringCipher::UseFetched(const std::string& Dir, std::shared_ptr<const Table> T)
{
    std::lock_guard<std::mutex> Guard(Lock);
    Put(FetchedTables, Dir, std::move(T));
}

void StringCipher::UseRebuilt(const std::string& Dir, std::shared_ptr<const Table> T)
{
    std::lock_guard<std::mutex> Guard(Lock);
    Put(RebuiltTables, Dir, std::move(T));
}

bool StringCipher::Decrypt(const Table* Cipher, const std::string& Raw, std::string& Text, bool* Sure)
{
    if (Sure != nullptr) *Sure = true;
    const auto Id = Raw.empty() ? 0 : (uint8_t)Raw[0];
    if ((Id & 0xC0) != 0x80)
    {
        Text = Raw;
        return true;
    }
    if (Cipher == nullptr || Raw.size() < 3) return false;
    const auto& Row = Cipher->Select[Id - 0x80];
    const auto B1 = (uint8_t)Raw[1];
    if (B1 >= Row.size() || Row[B1] < 0) return false;
    const auto& C = Cipher->Ciphers[(size_t)Row[B1]];
    if (Raw.size() - 3 > C.size()) return false;
    std::string Out(Raw.size() - 3, '\0');
    for (size_t I = 0; I < Out.size(); I++)
    {
        if (Sure != nullptr && C[I].Guessed) *Sure = false;
        const auto Byte = (uint8_t)Raw[I + 3];
        const uint8_t V = Byte != C[I].K ? (uint8_t)(Byte ^ C[I].K) : Byte;
        const uint8_t R = C[I].R & 7;
        Out[I] = (char)(R ? (uint8_t)((V << R) | (V >> (8 - R))) : V);
    }
    Text = std::move(Out);
    return true;
}

bool StringCipher::HashChecks(const std::string& Raw, const std::string& Text)
{
    if (Raw.size() < 3 || ((uint8_t)Raw[0] & 0xC0) != 0x80) return true;
    uint64_t H = 0xCBF29CE484222325ull;
    for (const char C : Text) H = (H ^ (uint8_t)(C >= 'A' && C <= 'Z' ? C + 32 : C)) * 0x100000001B3ull;
    return (uint8_t)(H >> 32) == (uint8_t)Raw[1];
}

bool StringCipher::Trusted(const std::string& Raw, const std::string& Text, bool Sure)
{
    if (!Sure) return false;
    return HashChecks(Raw, Text) || std::any_of(Text.begin(), Text.end(), [](char C) { return (uint8_t)C >= 0x80; });
}
