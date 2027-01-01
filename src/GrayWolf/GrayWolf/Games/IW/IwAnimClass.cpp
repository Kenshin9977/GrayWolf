#include "stdafx.h"

#include "Games/IW/IwAnimClass.h"

#include "ExportNaming.h"
#include "ExportWriters.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <format>

namespace fs = std::filesystem;

namespace IwAnimClass
{
    void Export(const Layout& L, const IwZoneAnimOwners::ZoneView& V, const std::string& Zone, const DiskGame::Context& C, DiskGame::Totals& T)
    {
        using Json = nlohmann::ordered_json;
        using DiskGame::Kind;
        using ExportNaming::At;
        // the asset (0x58): name, state machine at 8, the notes' count at 0x20 and their three lists of script
        // strings; the machine (0x18): name, states' count at 4 and list at 8
        constexpr int64_t MachineAt = 8, NoteCountAt = 0x20, NoteAt = 0x28, NoteAliasAt = 0x30, NoteOptionAt = 0x38, Size = 0x58;
        auto& Kt = T.Kinds[Kind::AnimClasses];
        const auto& Img = *V.Image;
        const auto Inside = [&](int64_t P, int64_t N) { return P >= 0 && P + N <= (int64_t)Img.size(); };
        const auto Follow = [&](int64_t P) {
            const uint64_t A = Inside(P, 8) ? At<uint64_t>(Img, P) : 0;
            return A != 0 ? V.Off(A) : (int64_t)-1;
        };
        const auto Slot = [&](int64_t P) -> std::string {
            const uint32_t S = Inside(P, 4) ? At<uint32_t>(Img, P) : 0;
            return S != 0 && V.Slots != nullptr && S < V.Slots->size() ? (*V.Slots)[S] : std::string();
        };
        for (const auto& I : V.Walk->Instances)
        {
            if (I.Owner >= V.Walk->OwnerNames.size() || V.Walk->OwnerNames[I.Owner] != "animclass" || !Inside(I.Pos, Size)) continue;
            const std::string Name = V.Text(I.Pos);
            if (Name.empty() || Name[0] == ',')
            {
                Kt.References++;
                continue;
            }
            if (!C.Wants(Kind::AnimClasses, Name)) continue;
            Kt.Seen++;
            Json J;
            J["name"] = Name;
            J["zone"] = Zone;
            Json States = Json::array();
            const int64_t M = Follow(I.Pos + MachineAt);
            const uint32_t Count = Inside(M, 0x18) ? At<uint16_t>(Img, M + 4) : 0;
            const int64_t List = Count != 0 ? Follow(M + 8) : -1;
            if (Count != 0 && !Inside(List, Count * L.StateSize))
            {
                T.Fail(Zone, Kind::AnimClasses, Name, "its states were not read");
                continue;
            }
            for (uint32_t K = 0; K < Count; K++)
            {
                const int64_t P = List + K * L.StateSize;
                Json S;
                S["name"] = Slot(P);
                // what a script waits on, the state's kind: move_loop, attack_anim, death_anim, traverse...
                S["notify"] = Slot(P + 4);
                Json Blend = Json::array();
                for (int B = 0; B < L.Blends; B++) Blend.push_back(ExportNaming::Shortest(At<float>(Img, P + 8 + 4 * B)));
                S["blend"] = std::move(Blend);
                Json Anims = Json::array();
                const uint8_t N = At<uint8_t>(Img, P + L.AnimCount);
                const int64_t A = N != 0 ? Follow(P + L.Anims) : -1;
                for (int64_t E = 0; E < N && Inside(A + 8 * E, 8); E++) Anims.push_back(Slot(A + 8 * E + 4));
                S["anims"] = std::move(Anims);
                States.push_back(std::move(S));
            }
            J["states"] = std::move(States);
            Json Notes = Json::array();
            const uint16_t N = At<uint16_t>(Img, I.Pos + NoteCountAt);
            const int64_t Note = Follow(I.Pos + NoteAt), Alias = Follow(I.Pos + NoteAliasAt), Option = Follow(I.Pos + NoteOptionAt);
            for (int64_t K = 0; K < N && Note >= 0; K++)
                Notes.push_back({ { "note", Slot(Note + 4 * K) }, { "sound", Alias >= 0 ? Slot(Alias + 4 * K) : "" }, { "option", Option >= 0 ? Slot(Option + 4 * K) : "" } });
            J["note_sounds"] = std::move(Notes);
            const std::string Text = J.dump(1, '\t', false, Json::error_handler_t::replace) + "\n";
            const fs::path File = fs::path(C.KindDir(Kind::AnimClasses)) / ExportNaming::SafeFileName(Zone) / (ExportNaming::SafeFileName(Name) + ".json");
            if (ExportWriters::WriteBytes(File, reinterpret_cast<const uint8_t*>(Text.data()), Text.size())) Kt.Written++;
            else T.Fail(Zone, Kind::AnimClasses, Name, "write failed");
        }
    }
}
