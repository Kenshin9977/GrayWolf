#pragma once

// The sound banks read last, kept from one preview to the next: a zone's banks list tens of thousands
// of sounds (Black Ops 4's mp_common 116 331), read and named again for each sound previewed.

#include "DiskGame.h"
#include "Hashing.h"
#include "ParallelFor.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// The last few T made, by what they were made from (Key: files with their sizes and times, settings). A T is
// never changed once kept, and a run holds its own share of it: dropped here meanwhile, it stays the run's.
template <class T>
class KeptFew
{
public:
    KeptFew(size_t Count, size_t Bytes) : MostCount(Count), MostBytes(Bytes) {}

    std::shared_ptr<const T> Get(const std::string& Key)
    {
        std::lock_guard<std::mutex> G(Lock);
        for (size_t I = 0; I < Held.size(); I++)
            if (Held[I].Key == Key)
            {
                std::rotate(Held.begin() + (ptrdiff_t)I, Held.begin() + (ptrdiff_t)I + 1, Held.end());   // the last one used, last
                return Held.back().Value;
            }
        return nullptr;
    }
    void Put(const std::string& Key, std::shared_ptr<const T> Value, size_t Bytes)
    {
        std::vector<Row> Gone;   // freed outside the lock
        std::lock_guard<std::mutex> G(Lock);
        if (Bytes > MostBytes) return;
        size_t Sum = Bytes;
        for (const Row& R : Held) Sum += R.Bytes;
        while (!Held.empty() && (Held.size() >= MostCount || Sum > MostBytes))
        {
            Sum -= Held.front().Bytes;
            Gone.push_back(std::move(Held.front()));
            Held.erase(Held.begin());
        }
        Held.push_back({ Key, std::move(Value), Bytes });
    }

private:
    struct Row
    {
        std::string Key;
        std::shared_ptr<const T> Value;
        size_t Bytes = 0;
    };
    const size_t MostCount, MostBytes;
    std::mutex Lock;
    std::vector<Row> Held;
};

// Files as a key of KeptFew: each one's path, size and write time
inline std::string FilesKey(const std::vector<std::string>& Files)
{
    std::string Key;
    for (const std::string& F : Files)
    {
        std::error_code Ec;
        const auto Size = std::filesystem::file_size(F, Ec);
        Key += F + '|' + std::to_string(Ec ? 0 : Size) + '|' + std::to_string(std::filesystem::last_write_time(F, Ec).time_since_epoch().count()) + '\n';
    }
    return Key;
}

// Which sounds of a list a run's picks may name: found by name, rather than every sound's name made and
// asked (Context::Wants, which still says yes or no to those found)
class SoundsByName
{
public:
    // Sound N, under a name it may be asked by (its path in the export, or its file name alone)
    void Add(uint32_t N, const std::string& Name)
    {
        // (or without what follows its last dot, as Wants takes it)
        const std::string Key = DiskGame::SoundNameKey(Name);
        Rows.emplace_back(Hashing::Fnv1a(Key), N);
        if (const size_t Dot = Key.rfind('.'); Dot != std::string::npos && Key.find('/', Dot) == std::string::npos)
            Rows.emplace_back(Hashing::Fnv1a(Key.substr(0, Dot)), N);
    }
    // Count sounds at once, Tell giving each one's names, on several threads
    using AddFn = std::function<void(const std::string&)>;
    static SoundsByName Of(size_t Count, const std::function<void(uint32_t N, const AddFn& Add)>& Tell)
    {
        constexpr size_t Each = 4096;
        std::vector<SoundsByName> Parts((Count + Each - 1) / Each);
        Maps::ParallelFor<char>(Parts.size(), 1, [&](size_t P, char&) {
            for (size_t N = P * Each; N < std::min(Count, (P + 1) * Each); N++)
                Tell((uint32_t)N, [&](const std::string& Name) { Parts[P].Add((uint32_t)N, Name); });
        });
        SoundsByName Out;
        for (const SoundsByName& P : Parts) Out.Rows.insert(Out.Rows.end(), P.Rows.begin(), P.Rows.end());
        Out.Ready();
        return Out;
    }
    void Ready()
    {
        std::sort(Rows.begin(), Rows.end());
        Rows.erase(std::unique(Rows.begin(), Rows.end()), Rows.end());
        Rows.shrink_to_fit();
    }
    size_t Bytes() const { return Rows.capacity() * sizeof(Rows[0]); }
    // The sounds Only may name, in the list's order; false when they must all be asked (a name cut short: "<its start>*")
    bool Find(const DiskGame::Selection& Only, std::vector<uint32_t>& Out) const
    {
        for (const auto& A : Only)
        {
            if (A.K != DiskGame::Kind::Sound) continue;
            if (A.Name.ends_with('*')) return false;
            const uint64_t Key = Hashing::Fnv1a(DiskGame::SoundNameKey(A.Name));
            for (auto It = std::lower_bound(Rows.begin(), Rows.end(), std::make_pair(Key, 0u)); It != Rows.end() && It->first == Key; ++It)
                Out.push_back(It->second);
        }
        std::sort(Out.begin(), Out.end());
        Out.erase(std::unique(Out.begin(), Out.end()), Out.end());
        return true;
    }

private:
    std::vector<std::pair<uint64_t, uint32_t>> Rows;
};
