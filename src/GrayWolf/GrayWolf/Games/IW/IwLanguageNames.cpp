#include "stdafx.h"

#include "Games/IW/IwLanguageNames.h"

#include "CoDAssets.h"
#include "WraithNameIndex.h"

#include <algorithm>
#include <cctype>

namespace
{
    // IwctxReaders::AssetHash, from a state: FNV-1a 64 of the lower-case text, '\' as '/'
    uint64_t Continue(uint64_t H, std::string_view Text)
    {
        for (const char C : Text)
        {
            char L = (char)std::tolower((unsigned char)C);
            if (L == '\\') L = '/';
            H = (H ^ (uint8_t)L) * 0x100000001B3ull;
        }
        return H;
    }
    constexpr uint64_t Basis = 0x47F5817A5EF961BAull, Mask = 0x7FFFFFFFFFFFFFFFull;

    // the inverse of FNV's prime modulo 2^64 (Newton: each step doubles the bits right)
    constexpr uint64_t InverseOf(uint64_t P)
    {
        uint64_t X = P;
        for (int I = 0; I < 6; I++) X *= 2 - P * X;
        return X;
    }
    constexpr uint64_t Unprime = InverseOf(0x100000001B3ull);
    static_assert(Unprime * 0x100000001B3ull == 1);
    // the state before Text (lower case, no '\\'), Continue's undone from its last character
    uint64_t Undo(uint64_t H, std::string_view Text)
    {
        for (size_t I = Text.size(); I-- > 0;) H = (H * Unprime) ^ (uint8_t)Text[I];
        return H;
    }
}

IwLanguageNames::IwLanguageNames(std::vector<std::string_view> Languages) : Suffixes(std::move(Languages))
{
    // "all": a sound every language shares (the index's names end in it the most)
    Suffixes.push_back("all");
}

// every index name whose last part is one of the suffixes, once per stem (the names the index
// already holds under another language share it)
void IwLanguageNames::Build()
{
    size_t Longest = 0;
    uint64_t Lengths = 0;    // bit n: a language n characters long
    for (const auto S : Suffixes)
    {
        Longest = std::max(Longest, S.size());
        Lengths |= 1ull << S.size();
    }
    const std::unordered_set<std::string_view> Known(Suffixes.begin(), Suffixes.end());
    char Last[64];
    for (const auto& [Key, N] : CoDAssets::AssetNameCache.NameDatabase)
    {
        // the last part, looked for only as far back as the longest language
        size_t Dot = N.size();
        for (size_t K = 0; K <= Longest && K < N.size(); K++)
            if (N[N.size() - 1 - K] == '.')
            {
                Dot = N.size() - 1 - K;
                break;
            }
        if (Dot == N.size() || Dot == 0) continue;
        const size_t Length = N.size() - Dot - 1;
        if (!(Lengths >> Length & 1)) continue;
        for (size_t K = 0; K < Length; K++) Last[K] = (char)std::tolower((unsigned char)N[Dot + 1 + K]);
        if (!Known.count(std::string_view(Last, Length))) continue;
        const uint64_t H = Continue(Basis, std::string_view(N).substr(0, Dot + 1)) & Mask;
        if (!Stems.try_emplace(H, Stem{ (uint32_t)Pool.size(), (uint32_t)(Dot + 1) }).second) continue;
        Pool.append(N, 0, Dot + 1);
        Held[H % Held.size()] = true;
    }
}

std::unordered_map<uint64_t, std::string> IwLanguageNames::Name(const std::unordered_set<uint64_t>& Unknown)
{
    std::unordered_map<uint64_t, std::string> Found;
    if (Unknown.empty()) return Found;
    std::call_once(Built, [this] { Build(); });
    // each hash with the language undone: the stem it was after, if any. Bit 63, which a hash does not
    // keep, never reaches the others (an odd product and a byte's xor), so 63 bits are compared
    for (const uint64_t U : Unknown)
        for (const auto Suffix : Suffixes)
        {
            const uint64_t H = Undo(U, Suffix) & Mask;
            if (!Held[H % Held.size()]) continue;
            if (const auto It = Stems.find(H); It != Stems.end())
                Found.try_emplace(U, Pool.substr(It->second.At, It->second.Length) + std::string(Suffix));
        }
    return Found;
}

size_t IwLanguageNames::Rename(const std::vector<uint64_t>& Hashes, std::vector<IwctxReaders::SoundEntry>& Found)
{
    std::unordered_set<uint64_t> Unknown;
    for (size_t K = 0; K < Found.size(); K++)
        if (Found[K].Full.rfind("xsound_", 0) == 0) Unknown.insert(Hashes[K] & Mask);
    const auto Named = Name(Unknown);
    size_t Count = 0;
    for (size_t K = 0; K < Found.size() && !Named.empty(); K++)
        if (const auto It = Named.find(Hashes[K] & Mask); It != Named.end() && Found[K].Full.rfind("xsound_", 0) == 0)
        {
            Found[K].Full = It->second;
            Count++;
        }
    return Count;
}
