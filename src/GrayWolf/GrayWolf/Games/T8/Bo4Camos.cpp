#include "stdafx.h"

// Black Ops 4's weapon camos, read and grouped by camo (Bo4Camos.h).

#include "Bo4Camos.h"

#include "ExportNaming.h"

#include <algorithm>
#include <format>
#include <map>
#include <unordered_map>

namespace Bo4Camos
{
    bool Each(const ZoneView& Z, int64_t Pos, const std::function<void(uint32_t Camo, uint32_t Set, const Raw& R)>& F,
              const std::function<void(uint32_t Camo, uint32_t Sets)>& Holds)
    {
        using ExportNaming::At;
        const ByteView& I = *Z.Image;
        const uint32_t Count = At<uint32_t>(I, Pos + 0x18);
        if (Count == 0) return true;
        const int64_t Sets = Z.Off(Z.Pointer(Pos + 0x10));
        if (Sets < 0 || Count > 4096) return false;
        for (uint32_t K = 0; K < Count; K++)
        {
            const int64_t Set = Sets + 0x10 * (int64_t)K;
            const uint32_t Mats = std::min<uint32_t>(At<uint32_t>(I, Set + 8), 256);
            const int64_t List = Mats ? Z.Off(Z.Pointer(Set)) : -1;
            if (List < 0) continue;
            if (Holds) Holds(K, Mats);
            for (uint32_t M = 0; M < Mats; M++)
            {
                const int64_t Cm = List + 0x20 * (int64_t)M;
                const uint16_t N = At<uint16_t>(I, Cm + 0x18);
                const int64_t Bases = N ? Z.Off(Z.Pointer(Cm)) : -1, Masks = N ? Z.Off(Z.Pointer(Cm + 8)) : -1,
                              Channels = N ? Z.Off(Z.Pointer(Cm + 0x10)) : -1;
                for (uint16_t B = 0; B < N; B++)
                {
                    Raw C;
                    if (Bases >= 0) C.Base = Z.Off(Z.Pointer(Bases + 8 * B));
                    if (Masks >= 0)
                        if (const uint64_t A = Z.Pointer(Masks + 8 * B); Z.Off(A) >= 0) C.Mask = Z.Off(A), C.MaskAddress = A;
                    if (Channels >= 0) C.Channel = Channels + 0x40 * (int64_t)B;
                    if (C.Channel >= 0)
                    {
                        const uint64_t Material = Z.Pointer(C.Channel);
                        if (const int64_t P = Z.Off(Material); P >= 0) C.Material = P, C.MaterialAddress = Material;
                        C.Detail = Z.Off(Z.Pointer(C.Channel + 0x28));
                    }
                    F(K, M, C);
                }
            }
        }
        return true;
    }

    void Lay(const ByteView& I, int64_t Ch, Channel& C)
    {
        using ExportNaming::At;
        C.Translation[0] = At<float>(I, Ch + 8), C.Translation[1] = At<float>(I, Ch + 0xc);
        C.Scale[0] = At<float>(I, Ch + 0x10), C.Scale[1] = At<float>(I, Ch + 0x14);
        C.Rotation = At<float>(I, Ch + 0x18), C.NormalBlend = At<float>(I, Ch + 0x1c), C.GlossBlend = At<float>(I, Ch + 0x20);
        C.Tint = At<uint32_t>(I, Ch + 0x24);
        C.DetailHeight = At<float>(I, Ch + 0x30), C.DetailScale[0] = At<float>(I, Ch + 0x34), C.DetailScale[1] = At<float>(I, Ch + 0x38);
    }

    bool Read(const ZoneView& Z, int64_t Pos, WeaponCamo& Out)
    {
        if (const uint32_t Count = ExportNaming::At<uint32_t>(*Z.Image, Pos + 0x18); Count <= 4096) Out.Camos.resize(Count);
        return Each(Z, Pos, [&](uint32_t K, uint32_t M, const Raw& R) {
            Channel C;
            if (R.Base >= 0) C.Base = Z.MaterialName(R.Base);
            if (R.Mask >= 0) C.Mask = Z.ImageName(R.Mask), C.MaskAddress = R.MaskAddress;
            if (R.Channel >= 0) Lay(*Z.Image, R.Channel, C);
            if (R.Material >= 0) C.Material = Z.MaterialName(R.Material), C.MaterialAddress = R.MaterialAddress;
            if (R.Detail >= 0) C.Detail = Z.ImageName(R.Detail);
            if (C.Base.empty() && C.Mask.empty() && C.Material.empty()) return;   // acts skips an empty one too
            Out.Camos[K][M].push_back(std::move(C));
        }, [&](uint32_t K, uint32_t Sets) { Out.Camos[K].resize(Sets); });
    }

    void Filled(const ZoneView& Z, int64_t Pos, std::vector<bool>& Filled)
    {
        using ExportNaming::At;
        const ByteView& I = *Z.Image;
        const uint32_t Count = At<uint32_t>(I, Pos + 0x18);
        const int64_t Sets = Count ? Z.Off(Z.Pointer(Pos + 0x10)) : -1;
        if (Sets < 0 || Count > 4096) return;
        if (Filled.size() < Count) Filled.resize(Count);
        for (uint32_t K = 0; K < Count; K++)
            if (At<uint32_t>(I, Sets + 0x10 * (int64_t)K + 8) != 0) Filled[K] = true;
    }

    namespace
    {
        using Json = nlohmann::ordered_json;

        // a cell's value without its #, &# or 8# prefix; "" for the tables' empty values
        std::string Value(const std::string& Cell)
        {
            size_t S = 0;
            if (Cell.rfind("&#", 0) == 0 || Cell.rfind("8#", 0) == 0) S = 2;
            else if (Cell.rfind("#", 0) == 0) S = 1;
            std::string V = Cell.substr(S);
            return V == "none" || V == "0" ? std::string() : V;
        }
        bool IsHex(const std::string& V)
        {
            return V.size() >= 8 && std::all_of(V.begin(), V.end(), [](char C) { return std::isxdigit((unsigned char)C) != 0; });
        }
        void Put(Json& J, const char* Key, const std::string& V)
        {
            if (!V.empty()) J[Key] = V;
        }

        // the facts the tables give: camo k's name hash and active camo infos (the index table), its
        // weapon option row (the attachment table, by the name hash) and its challenges (by name)
        struct Facts
        {
            std::map<size_t, std::vector<std::string>> Index;             // index -> the index table's row
            std::unordered_map<std::string, std::vector<std::string>> Options;   // name hash -> attachment table row
            std::unordered_map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> Unlocks;   // name -> (table, row)
        };
        Facts Read(const std::vector<Table>& Tables)
        {
            Facts F;
            for (const auto& T : Tables)
            {
                const auto Row = [&](uint32_t R) {
                    return std::vector<std::string>(T.Cells.begin() + (size_t)R * T.Columns, T.Cells.begin() + (size_t)(R + 1) * T.Columns);
                };
                if (T.Cells.size() != (size_t)T.Columns * T.Rows) continue;
                // the index table: {index, "camo", #<name hash>, #mp info, #zm info, flag, #wz info, , #icon}
                size_t CamoRows = 0;
                for (uint32_t R = 0; T.Columns >= 9 && T.Columns <= 12 && R < T.Rows; R++)
                    CamoRows += T.Cells[(size_t)R * T.Columns + 1] == "camo";
                if (CamoRows >= 32)
                {
                    for (uint32_t R = 0; R < T.Rows; R++)
                    {
                        auto Cells = Row(R);
                        if (Cells[1] != "camo") continue;
                        const int I = std::atoi(Cells[0].c_str());
                        if (I > 0) F.Index.emplace((size_t)(I - 1), std::move(Cells));
                    }
                    continue;
                }
                for (uint32_t R = 0; R < T.Rows; R++)
                {
                    auto Cells = Row(R);
                    // the attachment table's weapon options: {index, "camo", "weaponoption", ..., #<name hash>}
                    if (T.Columns >= 24 && Cells[1] == "camo" && Cells[2] == "weaponoption") F.Options.emplace(Value(Cells.back()), std::move(Cells));
                    // a challenge whose reward (16) is a camo
                    else if (T.Columns >= 17 && Cells[16].rfind("camo_", 0) == 0 && Cells[3].rfind("#", 0) == 0)
                        F.Unlocks[Cells[16]].emplace_back(T.Name, std::move(Cells));
                }
            }
            return F;
        }

        // camo K's name, and its facts as the camo JSON's "item"
        std::string NameOf(const Facts& F, size_t K, Json& Item, std::string& Hash, std::string& DisplayKey)
        {
            const auto It = F.Index.find(K);
            if (It == F.Index.end()) return std::format("camo_index_{}", K);
            const auto& R = It->second;
            Hash = Value(R[2]);
            std::string Name = IsHex(Hash) ? "camo_" + Hash : Hash;
            if (const auto O = F.Options.find(Hash); O != F.Options.end())
            {
                const auto& C = O->second;
                Name = C[4];
                Put(Item, "reference", C[4]);
                // localized strings' keys, as the localize kind names those no index knows
                const auto Key = [](const std::string& V) { return IsHex(V) ? "localize_" + V : V; };
                DisplayKey = Key(Value(C[3]));
                Put(Item, "display_name_key", DisplayKey);
                Put(Item, "description_key", Key(Value(C[7])));
                Put(Item, "icon", Value(C[6]));
                Put(Item, "mode", C[20]);
                Put(Item, "category", Value(C[22]));
                Put(Item, "weapon", Value(C[23]));
                Put(Item, "option_index", C[0]);
            }
            else if (!IsHex(Hash)) Item["reference"] = Hash;
            Json Active;
            Put(Active, "mp", Value(R[3]));
            Put(Active, "zm", Value(R[4]));
            Put(Active, "wz", Value(R[6]));
            if (!Active.empty()) Item["active_camo_info"] = std::move(Active);
            if (R.size() > 8) Put(Item, "store_icon", Value(R[8]));
            return Name;
        }

        Json Floats(const float* V, size_t N)
        {
            Json A = Json::array();
            for (size_t I = 0; I < N; I++) A.push_back(V[I]);
            return A;
        }
    }

    std::vector<Named> Names(const std::vector<Table>& Tables, const std::vector<bool>& Filled)
    {
        const Facts F = Read(Tables);
        std::vector<Named> Out;
        std::set<std::string> Seen;
        for (size_t K = 0; K < Filled.size(); K++)
        {
            if (!Filled[K]) continue;
            Named N;
            N.Index = K;
            N.Name = NameOf(F, K, N.Item, N.Hash, N.DisplayKey);
            if (!IsHex(N.Hash)) N.Hash.clear();
            if (!Seen.insert(ExportNaming::Lower(N.Name)).second) N.Name += std::format("_{}", K);
            if (const auto U = F.Unlocks.find(N.Name); U != F.Unlocks.end())
            {
                N.Unlocks = Json::array();
                for (const auto& [Table, R] : U->second)
                    N.Unlocks.push_back({ { "table", Table }, { "weapon_class", Value(R[3]) }, { "stat", Value(R[4]) }, { "challenge", Value(R[5]) },
                                          { "target", R[2] }, { "xp", R[6] } });
            }
            Out.push_back(std::move(N));
        }
        return Out;
    }

    std::vector<Camo> Camos(const Source& S, const std::function<bool(const std::string& Name)>& Wants)
    {
        std::unordered_map<uint64_t, Treyarch::EffectZone::MaterialInfo> Materials;   // read once, by address
        std::vector<Camo> Out;
        for (const Named& N : S.Camos)
        {
            const size_t K = N.Index;
            if (!Wants(N.Name)) continue;
            Camo C;
            C.Name = N.Name;
            Json& J = C.Json;
            J["name"] = C.Name;
            J["index"] = K;
            if (!N.Hash.empty()) J["id"] = N.Hash;
            J["zone"] = S.Zone;
            Json Item = N.Item;
            if (const std::string D = S.Display ? S.Display(N.Name) : std::string(); !D.empty())
            {
                Json Named1 = { { "display_name", D } };
                Named1.update(Item);
                Item = std::move(Named1);
            }
            if (!Item.empty()) J["item"] = std::move(Item);
            if (!N.Unlocks.empty()) J["unlocks"] = N.Unlocks;
            // each image once, with what the camo uses it as
            std::map<std::string, std::set<std::string>> Uses;
            std::map<std::string, uint64_t> CamoMaterials;
            Json Weapons = Json::array();
            for (const auto& W : S.Weapons)
            {
                if (K >= W.Camos.size() || W.Camos[K].empty()) continue;
                Json Sets = Json::array();
                for (const auto& Set : W.Camos[K])
                {
                    Json Chs = Json::array();
                    for (const auto& Ch : Set)
                    {
                        Json E;
                        Put(E, "base_material", Ch.Base);
                        Put(E, "mask", Ch.Mask);
                        Put(E, "camo_material", Ch.Material);
                        // only what differs from channel_defaults (4,307 channels on Dark Matter)
                        if (Ch.Translation[0] != 0 || Ch.Translation[1] != 0) E["translation"] = Floats(Ch.Translation, 2);
                        if (Ch.Scale[0] != 1 || Ch.Scale[1] != 1) E["scale"] = Floats(Ch.Scale, 2);
                        if (Ch.Rotation != 0) E["rotation"] = Ch.Rotation;
                        if (Ch.NormalBlend != 1) E["normal_blend"] = Ch.NormalBlend;
                        if (Ch.GlossBlend != 1) E["gloss_blend"] = Ch.GlossBlend;
                        if (Ch.Tint != 0) E["albedo_tint"] = std::format("{:08x}", Ch.Tint);
                        Put(E, "detail_map", Ch.Detail);
                        if (!Ch.Detail.empty()) E["detail_height"] = Ch.DetailHeight, E["detail_scale"] = Floats(Ch.DetailScale, 2);
                        Chs.push_back(std::move(E));
                        if (!Ch.Mask.empty()) Uses[Ch.Mask].insert("mask");
                        if (!Ch.Detail.empty()) Uses[Ch.Detail].insert("detail_map");
                        if (!Ch.Material.empty()) CamoMaterials.try_emplace(Ch.Material, Ch.MaterialAddress);
                    }
                    Sets.push_back(std::move(Chs));
                }
                Weapons.push_back({ { "weapon_camo", W.Name }, { "weapons", W.Weapons }, { "materials", std::move(Sets) } });
            }
            // the camo materials (the pattern itself), their images by the material reader
            Json Mats = Json::array();
            for (const auto& [Name, Address] : CamoMaterials)
            {
                Json M;
                M["name"] = Name;
                auto It = Materials.find(Address);
                if (It == Materials.end())
                {
                    Treyarch::EffectZone::MaterialInfo Info;
                    if (!S.Material || !S.Material(Address, Info)) Info = {};
                    It = Materials.emplace(Address, std::move(Info)).first;
                }
                Put(M, "techset", It->second.Techset);
                Json Is = Json::array();
                for (const auto& I : It->second.Images)
                {
                    if (I.Name.empty() || I.Name[0] == '$') continue;
                    Json E;
                    Put(E, "usage", I.Usage);
                    E["semantic"] = std::format("{:08x}", I.Semantic);
                    E["image"] = I.Name;
                    Is.push_back(std::move(E));
                    Uses[I.Name].insert("camo");
                }
                M["images"] = std::move(Is);
                Mats.push_back(std::move(M));
            }
            Json Images = Json::array();
            for (const auto& [Name, As] : Uses)
            {
                Json E;
                E["image"] = Name;
                ImageFacts I;
                if (S.ImageNamed && S.ImageNamed(Name, I))
                {
                    E["image_id"] = std::format("{:x}", I.Hash);
                    E["width"] = I.Width, E["height"] = I.Height, E["format"] = I.Format;
                    E["where"] = I.Here ? "zone" : "named";
                }
                else E["where"] = "elsewhere";
                E["used_as"] = Json(std::vector<std::string>(As.begin(), As.end()));
                Images.push_back(std::move(E));
                C.Images.insert(Name);
            }
            J["images"] = std::move(Images);
            J["materials"] = std::move(Mats);
            J["channel_defaults"] = { { "translation", { 0.0, 0.0 } }, { "scale", { 1.0, 1.0 } }, { "rotation", 0.0 },
                                      { "normal_blend", 1.0 }, { "gloss_blend", 1.0 }, { "albedo_tint", "00000000" } };
            J["weapons"] = std::move(Weapons);
            Out.push_back(std::move(C));
        }
        return Out;
    }
}
