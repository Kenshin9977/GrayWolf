#include "stdafx.h"

#include "Games/IW/IwPieces.h"

#include <algorithm>
#include <cstring>

namespace IwPieces
{
    // The offsets are the profiles' tables' (xmodel, scriptable and the readers they call): bo6, bo6sp,
    // bo7 (mw4 and mw4sp the same), mwiii, mwiii_sp
    const Layout BlackOps6{ 0x78, 0x5c, 0x30, 0x70, 0x30, 0x38, 0x30, 0x14, 0x18, 0x28, 0x10, 4, 0x18, false, 34, 0, 0x10 };
    const Layout BlackOps6Campaign{ 0x80, 0x44, 0x30, 0x70, 0x30, 0x38, 0x30, 0x14, 0x18, 0x28, 0x10, 4, 0x18, false, 34, 0, 0x10 };
    const Layout BlackOps7{ 0x70, 0x64, 0x30, 0x70, 0x30, 0x38, 0x30, 0x10, 0x18, 0x18, 0xc, 2, 0x10, false, 34, 0, 0x10 };
    const Layout ModernWarfare3{ 0x80, 0x44, 0x30, 0x68, 0x2c, 0x30, 0xd0, 0x14, 0x18, 0xb0, 0x10, 4, 0x18, true, 32, 8, 0x18 };
    const Layout ModernWarfare3Campaign{ 0xa0, 0x44, 0x30, 0x68, 0x2c, 0x30, 0xd0, 0x14, 0x18, 0xb0, 0x10, 4, 0x18, true, 32, 8, 0x18 };

    namespace
    {
        constexpr uint64_t Off = 0x1a249b1921e2bdeaull;   // the state name "off" (the games' script string hash)
        constexpr uint32_t MaxStates = 256, MaxEvents = 1024;

        template <class T>
        T Get(const Locate& At, uint64_t Address)
        {
            T V{};
            if (const uint8_t* P = At(Address, sizeof(T))) std::memcpy(&V, P, sizeof(T));
            return V;
        }
        std::string Text(const Locate& At, uint64_t Address)
        {
            std::string S;
            for (const uint8_t* P; Address != 0 && S.size() < 256 && (P = At(Address + S.size(), 1)) != nullptr && *P != 0;) S.push_back((char)*P);
            return S;
        }
        // the models a state attaches
        std::vector<Piece> Attached(const Layout& L, const Locate& At, uint64_t State)
        {
            std::vector<Piece> Out;
            const uint32_t N = Get<uint32_t>(At, State + L.EventCount);
            const uint64_t Events = Get<uint64_t>(At, State + L.Events);
            if (N == 0 || N > MaxEvents || At(Events, (uint64_t)N * L.EventSize) == nullptr) return Out;
            for (uint32_t K = 0; K < N; K++)
            {
                const uint64_t E = Events + (uint64_t)K * L.EventSize;
                if ((L.TypeSize == 2 ? Get<uint16_t>(At, E + L.Type) : Get<uint32_t>(At, E + L.Type)) != L.Attach) continue;
                const uint64_t D = L.Inline ? E + L.Data : Get<uint64_t>(At, E + L.Data);
                if (At(D, (uint64_t)L.Model + 8) == nullptr) continue;
                if (const uint64_t Model = Get<uint64_t>(At, D + L.Model); Model != 0) Out.push_back({ Model, Text(At, Get<uint64_t>(At, D + L.Tag)) });
            }
            return Out;
        }
    }

    std::vector<Piece> Of(const Layout& L, const Locate& At, uint64_t Model)
    {
        std::vector<Piece> Out;
        const uint64_t Scriptable = Get<uint64_t>(At, Model + L.Scriptable);
        if (Scriptable == 0 || At(Scriptable, (uint64_t)L.PartCount + 1) == nullptr) return Out;
        const uint64_t Parts = Get<uint64_t>(At, Scriptable + L.Parts);
        const uint32_t PartCount = Get<uint8_t>(At, Scriptable + L.PartCount);
        if (At(Parts, (uint64_t)PartCount * L.PartSize) == nullptr) return Out;
        // itself as an event names it: its address, or its name's hash (at 0; bit 63 marks one)
        const uint64_t Hash = Get<uint64_t>(At, Model) & ~(1ull << 63);
        for (uint32_t P = 0; P < PartCount; P++)
        {
            const uint64_t Part = Parts + (uint64_t)P * L.PartSize, States = Get<uint64_t>(At, Part + L.States);
            const uint32_t N = Get<uint32_t>(At, Part + L.StateCount);
            if (N == 0 || N > MaxStates || At(States, (uint64_t)N * L.StateSize) == nullptr) continue;
            std::vector<Piece> Shown;
            bool Found = false;
            for (uint32_t S = 0; S < N; S++)
            {
                std::vector<Piece> Here = Attached(L, At, States + (uint64_t)S * L.StateSize);
                for (const Piece& X : Here)
                    if (X.Model == Model || (Hash != 0 && (X.Model & ~(1ull << 63)) == Hash)) return {};
                if (S > 0) std::erase_if(Here, [](const Piece& X) { return !X.Tag.empty(); });
                if (Found || Here.empty()) continue;
                Found = S > 0 || Get<uint64_t>(At, States) != Off;
                Shown = std::move(Here);
            }
            for (Piece& X : Shown)
                if (std::none_of(Out.begin(), Out.end(), [&](const Piece& Y) { return Y.Model == X.Model && Y.Tag == X.Tag; })) Out.push_back(std::move(X));
        }
        return Out;
    }

    std::string SelfTest()
    {
        // a model and its scriptable laid out as Layout says: one part per case, its states {name, models, tag}
        struct State
        {
            uint64_t Name;
            uint64_t Model;       // 0: attaches none
            const char* Tag;
            uint32_t Type = 0;    // 0: the attach event
        };
        const auto Shows = [](const Layout& L, const std::vector<std::vector<State>>& Parts) {
            constexpr uint64_t Base = 0x10000;
            std::vector<uint8_t> B(0x10000);
            uint64_t End = 0x400;
            const auto Put = [&](uint64_t At, auto V) { std::memcpy(B.data() + At, &V, sizeof(V)); };
            const auto Take = [&](int64_t N) { const uint64_t At = End; End += (uint64_t)(N + 15) / 16 * 16; return At; };
            const uint64_t Sc = Take(0x200), List = Take(L.PartSize * (int64_t)Parts.size());
            Put(L.Scriptable, Base + Sc);
            Put(Sc + L.PartCount, (uint8_t)Parts.size());
            Put(Sc + L.Parts, Base + List);
            for (size_t P = 0; P < Parts.size(); P++)
            {
                const uint64_t States = Take(L.StateSize * (int64_t)Parts[P].size());
                Put(List + P * L.PartSize + L.StateCount, (uint32_t)Parts[P].size());
                Put(List + P * L.PartSize + L.States, Base + States);
                for (size_t S = 0; S < Parts[P].size(); S++)
                {
                    const State& X = Parts[P][S];
                    const uint64_t At = States + S * L.StateSize;
                    Put(At, X.Name);
                    if (X.Model == 0) continue;
                    const uint64_t E = Take(L.EventSize), D = L.Inline ? E + L.Data : Take(0x40), T = Take((int64_t)std::strlen(X.Tag) + 1);
                    Put(At + L.EventCount, (uint32_t)1);
                    Put(At + L.Events, Base + E);
                    const uint32_t Type = X.Type ? X.Type : L.Attach;
                    if (L.TypeSize == 2) Put(E + L.Type, (uint16_t)Type);
                    else Put(E + L.Type, Type);
                    if (!L.Inline) Put(E + L.Data, Base + D);
                    std::memcpy(B.data() + T, X.Tag, std::strlen(X.Tag));
                    Put(D + L.Tag, Base + T);
                    Put(D + L.Model, X.Model);
                }
            }
            std::string Out;
            for (const Piece& X : Of(L, [&](uint64_t A, uint64_t N) { return A >= Base && A - Base + N <= B.size() ? B.data() + (A - Base) : nullptr; }, Base))
                Out += std::to_string(X.Model) + (X.Tag.empty() ? "" : "@" + X.Tag) + " ";
            return Out;
        };
        for (const Layout* L : { &BlackOps6, &BlackOps6Campaign, &BlackOps7, &ModernWarfare3, &ModernWarfare3Campaign })
        {
            if (Shows(*L, { { { 1, 11, "" }, { 2, 12, "", 16 } }, { { 1, 13, "" } }, { { 1, 13, "" } } }) != "11 13 ") return "an intact part's model, its debris left out, each once";
            if (Shows(*L, { { { 1, 0, "" }, { 2, 21, "" }, { 3, 22, "" } } }) != "21 ") return "a part turned on by script: its first state with a model";
            if (Shows(*L, { { { Off, 31, "" }, { 2, 32, "" } } }) != "32 ") return "a part \"off\" first: its next state";
            if (Shows(*L, { { { Off, 31, "" } } }) != "31 ") return "a part only \"off\"";
            if (Shows(*L, { { { 1, 41, "tag_a" } }, { { 1, 0, "" }, { 2, 42, "tag_b" } } }) != "41@tag_a ") return "a piece on a tag kept, a thing held for a moment left out";
            if (Shows(*L, { { { 1, 51, "" } }, { { 1, 52, "" }, { 2, 0x10000, "" } } }) != "") return "a piece of its own scriptable is no body";
        }
        return {};
    }
}
