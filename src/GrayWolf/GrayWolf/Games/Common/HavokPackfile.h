#pragma once

// Havok's binary packfiles (hkPackfileHeader version 11, 64-bit little endian, hk_2014.x: Infinite
// Warfare's collision, Black Ops III's AI navigation): the contents section's objects (virtual
// fixups: offset, class name) and pointers (local fixups to the same section, global ones to a
// section's offset); everything as offsets into the contents section. Packfiles carry no member
// layout: a reader knows its classes' offsets (they are those of the SDK that wrote the file).

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Havok
{
    class Packfile
    {
    public:
        bool Open(const uint8_t* Data, size_t Size)
        {
            B = Data, N = Size;
            Local.clear(), Classes.clear();
            if (Get<uint32_t>(0) != 0x57E0E057 || Get<uint32_t>(4) != 0x10C0C010) return false;
            if (Get<int32_t>(12) != 11 || Get<uint8_t>(16) != 8 || Get<uint8_t>(17) != 1) return false;
            const int32_t Sections = Get<int32_t>(20), Contents = Get<int32_t>(24);
            if (Sections <= 0 || Sections > 16 || Contents < 0 || Contents >= Sections) return false;
            Version.clear();
            for (size_t K = 40; K < 56 && K < N && B[K]; K++) Version += (char)B[K];
            // a section header (0x40 each from 0x40): its tag, then start, local fixups, global
            // fixups, virtual fixups, exports, imports, end
            std::vector<std::array<int32_t, 7>> Sec(Sections);
            for (int32_t K = 0; K < Sections; K++)
                for (int J = 0; J < 7; J++) Sec[K][J] = Get<int32_t>(0x40 + K * 0x40 + 20 + J * 4);
            const auto& S = Sec[Contents];
            Base = S[0];
            if (Base < 0 || (size_t)Base + S[6] > N) return false;
            Length = S[1];
            for (int64_t O = S[1]; O + 8 <= S[2]; O += 8)
                if (const int32_t Src = Get<int32_t>(Base + O); Src != -1) Local[Src] = Get<int32_t>(Base + O + 4);
            for (int64_t O = S[2]; O + 12 <= S[3]; O += 12)
                if (const int32_t Src = Get<int32_t>(Base + O); Src != -1 && Get<int32_t>(Base + O + 4) == Contents)
                    Local[Src] = Get<int32_t>(Base + O + 8);
            for (int64_t O = S[3]; O + 12 <= S[4]; O += 12)
            {
                const int32_t Src = Get<int32_t>(Base + O), Section = Get<int32_t>(Base + O + 4);
                if (Src == -1 || Section < 0 || Section >= Sections) continue;
                const int64_t Name = (int64_t)Sec[Section][0] + Get<int32_t>(Base + O + 8);
                std::string Class;
                for (int64_t C = Name; C >= 0 && (size_t)C < N && B[C] && Class.size() < 128; C++) Class += (char)B[C];
                Classes[Src] = Class;
            }
            return true;
        }
        template <class T>
        T At(int64_t Off) const
        {
            T V{};
            if (Off >= 0 && Off < Length && (size_t)Off + sizeof(T) <= (size_t)Length) std::memcpy(&V, B + Base + Off, sizeof(T));
            return V;
        }
        // where the pointer at Off points (-1: null or elsewhere)
        int64_t Ptr(int64_t Off) const
        {
            const auto It = Local.find((int32_t)Off);
            return It == Local.end() ? -1 : It->second;
        }
        // an hkArray at Off: its data and size
        std::pair<int64_t, int32_t> Array(int64_t Off) const
        {
            const int32_t Count = At<int32_t>(Off + 8);
            return { Count > 0 ? Ptr(Off) : -1, (std::max)(Count, 0) };
        }
        std::string ClassOf(int64_t Off) const
        {
            const auto It = Classes.find((int32_t)Off);
            return It == Classes.end() ? std::string() : It->second;
        }
        // the first object of a class (by offset), -1 when none
        int64_t ObjectOf(const std::string& Class) const
        {
            int64_t Best = -1;
            for (const auto& [Off, Name] : Classes)
                if (Name == Class && (Best < 0 || Off < Best)) Best = Off;
            return Best;
        }
        std::string String(int64_t Off) const
        {
            std::string S;
            for (int64_t C = Off; C >= 0 && C < Length && B[Base + C] && S.size() < 512; C++) S += (char)B[Base + C];
            return S;
        }
        bool Has(int64_t Off, int64_t Bytes) const { return Off >= 0 && Bytes >= 0 && Off + Bytes <= Length; }
        // the contents section's bytes
        const uint8_t* Contents() const { return B + Base; }
        size_t ContentsSize() const { return (size_t)Length; }
        const std::string& Sdk() const { return Version; }   // "hk_2014.2.0-r1"

    private:
        template <class T>
        T Get(int64_t Off) const
        {
            T V{};
            if (Off >= 0 && (size_t)Off + sizeof(T) <= N) std::memcpy(&V, B + Off, sizeof(T));
            return V;
        }
        const uint8_t* B = nullptr;
        size_t N = 0;
        int64_t Base = 0, Length = 0;
        std::string Version;
        std::unordered_map<int32_t, int32_t> Local;
        std::unordered_map<int32_t, std::string> Classes;
    };
}
