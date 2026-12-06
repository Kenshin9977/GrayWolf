#include "stdafx.h"

// The camo table's facts (IwCamoTable.h): code_post_gfx loaded beside, its string tables read
// straight from the loaded bytes; the texts their keys name looked up by the install index.

#include "Games/IW/IwCamoTable.h"

#include "ByteView.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "Games/IW/IwBesideZones.h"

#include <mutex>

namespace IwCamoTable
{
    const Facts& Read(const Source& S)
    {
        static std::mutex Lock;
        static std::map<std::string, Facts> Done;   // by profile and install
        const std::lock_guard<std::mutex> G(Lock);
        const std::string Key = std::string(S.Profile) + "|" + S.Install;
        if (const auto It = Done.find(Key); It != Done.end()) return It->second;
        Facts& Out = Done[Key];
        std::vector<std::string> Paths;
        if (const std::string P = S.Pull ? S.Pull("code_post_gfx.ff") : std::string(); !P.empty()) Paths.push_back(P);
        if (Paths.empty())
        {
            Out.Counts["camo_table_missing"]++;
            return Out;
        }
        std::string Error;
        const auto* Loaded = ExportWriters::ZoneProfile(S.Profile, Error);
        if (Loaded == nullptr) return Out;
        IwBeside::Set Zones;
        Zones.Load(Paths, *Loaded, 1ull << 44, Out.Counts);
        const auto Text = [&](uint64_t Address) {
            std::string T;
            for (const uint8_t* P; T.size() < 4096 && (P = Zones.Locate(Address + T.size(), 1)) != nullptr && *P != 0;) T.push_back((char)*P);
            return T;
        };
        const auto U64 = [&](uint64_t Address) -> uint64_t {
            const uint8_t* P = Zones.Locate(Address, 8);
            return P == nullptr ? 0 : ExportNaming::At<uint64_t>(ByteView(P, 8), 0);
        };
        const auto U32 = [&](uint64_t Address) -> uint32_t { return (uint32_t)U64(Address); };
        const auto Clear = [&](const std::string& Raw) { return S.Clear ? S.Clear(Raw) : Raw; };
        // a string table's cells by its name: stringtable (0x30) {name 0, u32 columns 8, rows 0xc,
        // i32 values 0x10, a u16 value index per cell 0x18, the values' strings 0x28}
        const auto Table = [&](const std::string& Name, uint32_t& Columns, std::vector<std::string>& Cells) {
            for (const auto& Z : Zones.All())
                for (const auto& I : Z->R.Instances)
                {
                    if (I.Owner >= Z->R.OwnerNames.size() || Z->R.OwnerNames[I.Owner] != "stringtable") continue;
                    const uint64_t A = Z->Base + (uint64_t)I.Pos;
                    if (Text(U64(A)) != Name) continue;
                    Columns = U32(A + 8);
                    const uint32_t Rows = U32(A + 0xc), Values = U32(A + 0x10);
                    const uint64_t Index = U64(A + 0x18), Strings = U64(A + 0x28);
                    if ((uint64_t)Columns * Rows > (1u << 22)) return false;
                    for (uint64_t K = 0; K < (uint64_t)Columns * Rows; K++)
                    {
                        const uint8_t* P = Zones.Locate(Index + K * 2, 2);
                        const uint16_t V = P == nullptr ? 0xffff : (uint16_t)(P[0] | (P[1] << 8));
                        Cells.push_back(V < Values ? Clear(Text(U64(Strings + (uint64_t)V * 8))) : std::string());
                    }
                    return true;
                }
            return false;
        };
        uint32_t Columns = 0, CatColumns = 0;
        std::vector<std::string> Cells, Categories;
        if (!Table("mp/camotable.csv", Columns, Cells) || Columns < 9)
        {
            Out.Counts["camo_table_missing"]++;
            return Out;
        }
        Table("mp/camocategorytable.csv", CatColumns, Categories);
        std::map<std::string, std::string> CategoryKeys;
        for (size_t R = 0; CatColumns >= 3 && (R + 1) * CatColumns <= Categories.size(); R++)
            CategoryKeys[Categories[R * CatColumns]] = Categories[R * CatColumns + 2];
        for (size_t R = 0; (R + 1) * Columns <= Cells.size(); R++)
        {
            const auto Cell = [&](size_t C) { return Cells[R * Columns + C]; };
            if (Cell(1).empty()) continue;
            Row W;
            W.Name = Cell(7), W.Unlock = Cell(5);
            if (const auto C = CategoryKeys.find(Cell(3)); C != CategoryKeys.end()) W.Category = C->second;
            auto& J = W.Json;
            J["table"] = "mp/camotable.csv";
            J["index"] = Cell(0);
            J["display_name_key"] = Cell(7);
            J["category"] = Cell(3);
            if (!W.Category.empty()) J["category_key"] = W.Category;
            J["unlock"] = Cell(4);
            if (!Cell(5).empty()) J["unlock_text_key"] = Cell(5);
            J["icon"] = Cell(8);
            Out.Rows[ExportNaming::Lower(Cell(1))] = std::move(W);
        }
        Out.Counts["camo_table_rows"] += Out.Rows.size();
        return Out;
    }

    void Asks(const Facts& F, const std::vector<std::string>& Camos, const std::string& Zone, std::vector<DiskGame::IDiskZone::LabelAsk>& Out)
    {
        for (const auto& C : Camos)
        {
            const auto It = F.Rows.find(ExportNaming::Lower(C));
            if (It == F.Rows.end()) continue;
            const DiskGame::AssetId A{ DiskGame::Kind::Camo, C };
            const Row& R = It->second;
            // (the zones' keys are lower case, the table's not: the index compares them without case)
            if (!R.Name.empty()) Out.push_back({ A, "name", { R.Name }, { Zone } });
            if (!R.Category.empty()) Out.push_back({ A, "category", { R.Category }, { Zone, "ui" } });
            if (!R.Unlock.empty()) Out.push_back({ A, "challenge", { R.Unlock }, { "ui", Zone } });
        }
    }

    void Describe(const Facts& F, const DiskGame::ZoneIndex* Index, nlohmann::ordered_json& J)
    {
        const std::string Name = J.value("name", std::string());
        const DiskGame::AssetId A{ DiskGame::Kind::Camo, Name };
        const auto Label = [&](const char* Role) { return Index != nullptr ? Index->Label(A, Role) : std::string(); };
        if (const std::string N = Label("name"); !N.empty()) J["display_name"] = N;
        if (const std::string C = Label("category"); !C.empty()) J["category_name"] = C;
        if (const std::string C = Label("challenge"); !C.empty()) J["challenge"] = C;
        if (const auto It = F.Rows.find(ExportNaming::Lower(Name)); It != F.Rows.end()) J["item"] = It->second.Json;
    }

    const char* GameOf(const std::string& Camo, const char* Own)
    {
        const std::string N = ExportNaming::Lower(Camo);
        return N.find("s4_") != std::string::npos ? "Vanguard" : N.find("t9") != std::string::npos ? "Black Ops Cold War" : Own;
    }
}
