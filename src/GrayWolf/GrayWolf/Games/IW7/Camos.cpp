#include "stdafx.h"

#include "Games/IW7/Camos.h"
#include "AppLog.h"
#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "Games/IW/IwBesideZones.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <sstream>

// How a camo is laid and moved, read in the weapons' shaders and the exe: graywolf-tools docs/games/IW7, "Camos".
// Deduced, not traced: the camo's images alone are taken (the constants are the weapon's), and a cell is the
// scriptable's value times the sheet's cells.
namespace IW7Camos
{
namespace
{
    using ExportNaming::At;
    using ExportNaming::Lower;
    using Materials::CamoMaterial;
    using Materials::ValueTrack;

    // the slots' names hashed (h = h * 33 ^ c)
    constexpr uint32_t ColorMap1 = 0xB60D1850, NormalMap1 = 0x9434AEDE, SpecularMap1 = 0xD2866322, SpecOcclusionMap1 = 0x4AB0FD05, EmissiveMap1 = 0xC089AC16,
                       SpecOcclusionMap = 0xA52C26B4;
    constexpr std::pair<uint32_t, const char*> Uses[] = { { ColorMap1, "colour" }, { NormalMap1, "normal" }, { SpecularMap1, "specular_gloss" },
                                                          { SpecOcclusionMap1, "occlusion" }, { EmissiveMap1, "emission" } };
    // the constants' names hashed: the tile and scroll, the turn and its centre, the second layer's emission
    constexpr uint32_t TileScroll = 0xF10CB9D6, Turn = 0x01B82B97, Emission = 0x4EE3BD56;

    bool Digits(const std::string& S, size_t From)
    {
        return From < S.size() && std::all_of(S.begin() + (std::ptrdiff_t)From, S.end(), [](char C) { return C >= '0' && C <= '9'; });
    }

    // Zones loaded beside, read by address
    struct Reader
    {
        const IwBeside::Set& Zones;
        template <class T> T Get(uint64_t A) const
        {
            const uint8_t* P = Zones.Locate(A, sizeof(T));
            return P == nullptr ? T{} : At<T>(ByteView(P, sizeof(T)), 0);
        }
        std::string Text(uint64_t A) const
        {
            std::string T;
            for (const uint8_t* P; A != 0 && T.size() < 512 && (P = Zones.Locate(A + T.size(), 1)) != nullptr && *P != 0;) T.push_back((char)*P);
            return T;
        }
        template <class F> void Each(const char* Type, const F& Do) const
        {
            for (const auto& Z : Zones.All())
                for (const auto& I : Z->R.Instances)
                    if (I.Owner < Z->R.OwnerNames.size() && Z->R.OwnerNames[I.Owner] == Type) Do(Z->Base + (uint64_t)I.Pos);
        }
    };

    // A value over the time: its keys, straight between them
    struct Line
    {
        std::vector<std::pair<double, double>> Keys;
        double At(double T) const
        {
            if (Keys.empty()) return 0;
            size_t N = 0;
            while (N + 1 < Keys.size() && Keys[N + 1].first <= T) N++;
            if (T <= Keys[0].first || N + 1 == Keys.size()) return Keys[N].second;
            const auto &A = Keys[N], &B = Keys[N + 1];
            return B.first > A.first ? A.second + (B.second - A.second) * (T - A.first) / (B.first - A.first) : B.second;
        }
        void To(double T, double Value, double Takes)
        {
            const double Now = At(T);
            while (!Keys.empty() && Keys.back().first > T) Keys.pop_back();
            Keys.emplace_back(T, Now), Keys.emplace_back(T + std::max(Takes, 0.0), Value);
        }
        Json Between(double From, double Until) const
        {
            std::vector<std::pair<double, double>> Own{ { From, At(From) } };
            for (const auto& K : Keys)
                if (K.first >= From && K.first < Until) Own.push_back(K);
            Own.emplace_back(Until, At(Until - 1e-6));
            // at one time: the value before and the value after, the first time's after alone
            Json Ks = Json::array();
            for (size_t K = 0; K < Own.size(); K++)
                if (K + 1 == Own.size() || Own[K + 1].first != Own[K].first || (K > 0 && Own[K - 1].first != Own[K].first))
                    Ks.push_back(Json::array({ std::round((Own[K].first - From) * 1e4) / 1e4, std::round(Own[K].second * 1e6) / 1e6 }));
            if (std::all_of(Ks.begin(), Ks.end(), [&](const Json& K) { return K[1] == Ks[0][1]; })) return Still();
            return Json{ { "period", std::round((Until - From) * 1e4) / 1e4 }, { "keys", std::move(Ks) } };
        }
        Json Still() const { return Json{ { "period", 0 }, { "keys", Json::array({ Json::array({ 0, std::round((Keys.empty() ? 0 : Keys.back().second) * 1e6) / 1e6 }) }) } }; }
    };

    // A camo's part of the scriptable played from its first state until its states come round: the keys of the round
    // after the first. ScriptablePartDef (0x68) {states' count 0x2c, states 0x30}; a state (0x58) {events' count 0xc, events
    // 0x10}; an event (0xb0) {type 0x10; a wait's least seconds 0x20; a parameter's number 0x20, value 0x24, seconds 0x38;
    // a change's state 0x50}
    Json Played(const Reader& R, uint64_t Part)
    {
        constexpr uint32_t ChangesState = 0, Waits = 1, SetsParameter = 0x15, Light = 8, Cell = 9, CellAgain = 10;
        const uint32_t Count = R.Get<uint32_t>(Part + 0x2c);
        const uint64_t States = R.Get<uint64_t>(Part + 0x30);
        if (Count == 0 || Count > 64) return {};
        Line Frame, Lit;
        double Again = 0, T = 0;
        std::vector<std::vector<double>> Entered(Count);
        std::optional<std::pair<double, double>> Round;
        for (uint32_t S = 0, Steps = 0; S < Count && Steps < 256; Steps++)
        {
            Entered[S].push_back(T);
            if (Entered[S].size() == 3)
            {
                Round = std::pair(Entered[S][1], Entered[S][2]);
                break;
            }
            const uint64_t State = States + 0x58 * S, Events = R.Get<uint64_t>(State + 0x10);
            uint32_t Next = Count;
            for (uint32_t E = 0, N = R.Get<uint32_t>(State + 0xc); E < N && E < 64 && Next == Count; E++)
            {
                const uint64_t Event = Events + 0xb0 * E;
                const uint32_t Type = R.Get<uint32_t>(Event + 0x10), Parameter = R.Get<uint32_t>(Event + 0x20);
                const float Value = R.Get<float>(Event + 0x24), Seconds = R.Get<float>(Event + 0x38);
                if (Type == Waits) T += std::max(R.Get<float>(Event + 0x20), 0.0f);
                else if (Type == ChangesState) Next = std::min(R.Get<uint32_t>(Event + 0x50), Count - 1);
                else if (Type == SetsParameter && Parameter == Light) Lit.To(T, Value, Seconds);
                else if (Type == SetsParameter && Parameter == Cell) Frame.To(T, Value, Seconds);
                else if (Type == SetsParameter && Parameter == CellAgain) Again = Seconds;
            }
            S = Next;
        }
        Json J;
        const bool Turns = Round && Round->second > Round->first;
        if (Again > 0) J["frame"] = Json{ { "period", Again }, { "keys", Json::array({ Json::array({ 0, 0 }), Json::array({ Again, 1 }) }) } };
        else if (!Frame.Keys.empty()) J["frame"] = Turns ? Frame.Between(Round->first, Round->second) : Frame.Still();
        if (!Lit.Keys.empty()) J["light"] = Turns ? Lit.Between(Round->first, Round->second) : Lit.Still();
        // a camo counting kills: a state for each, the first played
        if (Count > 2) J["states"] = Count, J["driven_by"] = "kills";
        return J;
    }

    void Parts(const Reader& R, uint64_t List, uint32_t Count, int Depth, std::map<std::string, Json>& Out)
    {
        if (Count > 4096 || Depth > 8) return;
        for (uint32_t K = 0; K < Count; K++)
        {
            const uint64_t P = List + 0x68 * (uint64_t)K;
            if (const std::string Name = R.Text(R.Get<uint64_t>(P)); IsCamo(Name) && !Out.count(Name))
                if (Json J = Played(R, P); !J.empty()) Out.emplace(Name, std::move(J));
            Parts(R, R.Get<uint64_t>(P + 0x48), R.Get<uint32_t>(P + 0x40), Depth + 1, Out);
        }
    }

    // mp/camotable.csv: stringtable (0x18) {name 0, columns 8, rows 0xc, cells 0x10 of {text, hash}}; a camo's own row is
    // the one whose name's key is its own (others, to come, are drawn as camo_01)
    void Table(const Reader& R, uint64_t A, std::map<std::string, Json>& Out)
    {
        const uint32_t Columns = R.Get<uint32_t>(A + 8), Rows = R.Get<uint32_t>(A + 0xc);
        const uint64_t Cells = R.Get<uint64_t>(A + 0x10);
        if (Columns < 13 || (uint64_t)Columns * Rows > 1u << 20) return;
        for (uint64_t Row = 0; Row < Rows; Row++)
        {
            const auto Is = [&](uint32_t C) { return R.Text(R.Get<uint64_t>(Cells + (Row * Columns + C) * 0x10)); };
            const std::string Name = Lower(Is(3));
            if (!IsCamo(Name) || Lower(Is(6)) != "lua_menu_" + Name || Out.count(Name)) continue;
            Json J;
            J["item"] = { { "table", "mp/camotable.csv" }, { "index", Is(0) }, { "display_name_key", Is(6) }, { "icon", Is(7) }, { "category", Is(11) }, { "unlock", Is(12) } };
            int Across = 1, Down = 1;
            std::istringstream(Is(5)) >> Across >> Down;
            if (Across * Down > 1 && Across <= 64 && Down <= 64) J["columns"] = Across, J["rows"] = Down;
            Out.emplace(Name, std::move(J));
        }
    }

    ValueTrack TrackOf(const Json& J, ValueTrack::Target On, float Times)
    {
        ValueTrack T;
        T.On = On, T.Period = J.value("period", 0.0f);
        for (const auto& K : J.value("keys", Json::array()))
        {
            ValueTrack::Key Key;
            Key.Time = K[0].get<float>(), Key.Value[0] = K[1].get<float>() * Times;
            T.Keys.push_back(Key);
        }
        T.Low = 0, T.High = T.Period;
        return T;
    }

    // How a weapon's material lays the camo (Places), and whether it says it
    struct Laying
    {
        float Tile[2] = { 1, 1 }, Scroll[2] = { 0, 0 }, Angle = 0, Rate = 0, Centre[2] = { 0, 0 }, Emits = 0;
        bool Said = false;
        explicit Laying(const std::string& Place)
        {
            std::istringstream In(Place);
            Said = (bool)(In >> Tile[0] >> Tile[1] >> Scroll[0] >> Scroll[1] >> Angle >> Rate >> Centre[0] >> Centre[1] >> Emits);
        }
    };
    // whether a weapon's material takes a camo
    bool TakenBy(const Materials::Source& Base)
    {
        return Base.BySemantic(SpecOcclusionMap) != nullptr && Base.BySemantic(ColorMap1) != nullptr && Lower(Base.Name).ends_with("_camo");
    }

    class Wear final : public Materials::ICamo
    {
    public:
        Wear(std::shared_ptr<const Json> Camo, std::string Display, std::function<std::string(const std::string&)> Of)
            : Camo(std::move(Camo)), Display(std::move(Display)), Of(std::move(Of))
        {
        }
        std::vector<XMaterial_t> MaterialsFor(const std::vector<std::string>& Bases) const override
        {
            if (Bases.empty()) return {};
            XMaterial_t M(0);
            M.MaterialName = Camo->value("name", std::string());
            for (const auto& I : Camo->value("images", Json::array()))
                for (const auto& [Semantic, Use] : Uses)
                    if (I.value("usage", std::string()) == Use) M.Images.emplace_back(ImageUsageType::Unknown, Semantic, ExportWriters::ImageElsewhere, I.value("image", std::string()));
            std::vector<XMaterial_t> Out;
            Out.push_back(std::move(M));
            return Out;
        }
        std::shared_ptr<Materials::CamoSet> Describe(const std::vector<Materials::Source>& Model, const std::vector<Materials::Source>& Worn) const override
        {
            if (Worn.size() != 1) return nullptr;
            auto Set = std::make_shared<Materials::CamoSet>();
            Set->Name = Camo->value("name", std::string()), Set->Display = Display;
            for (const Materials::Source& Base : Model)
            {
                if (!TakenBy(Base)) continue;
                CamoMaterial M = Laid(Worn[0], Of ? Of(Base.Name) : std::string());
                if (M.Stack.Through.Empty()) return nullptr;
                M.Base = Base.Name, M.Mask = { Base.BySemantic(SpecOcclusionMap)->Path, 0, false };
                Set->Materials.push_back(std::move(M));
            }
            return Set->Materials.empty() ? nullptr : Set;
        }

    private:
        CamoMaterial Laid(const Materials::Source& Own, const std::string& Place) const
        {
            const auto Image = [&](uint32_t Semantic) {
                const auto* I = Own.BySemantic(Semantic);
                return I != nullptr ? I->Path : std::string();
            };
            CamoMaterial M;
            M.Material = Own.Name, M.MaterialLayer = 1;
            M.Stacked = M.KeepsBaseNormal = M.SecondUV = M.OwnSpecular = true, M.NormalBlend = 1;
            Materials::UvMotion& U = M.Motion;
            U.Corner = true;
            const Laying L(Place);
            if (!L.Said) M.Unread.push_back("how the weapon's material lays it");
            std::copy_n(L.Tile, 2, U.Tile);
            // (the motion tiles before it turns, the shader after: the same for a tile even both ways)
            const float Cos = std::cos(L.Angle), Sin = std::sin(L.Angle);
            U.Rotate = L.Angle * 57.29577951f, U.TurnRate = L.Rate * 57.29577951f;
            U.Offset[0] = (Cos * L.Centre[0] - Sin * L.Centre[1]) * U.Tile[0], U.Offset[1] = (Sin * L.Centre[0] + Cos * L.Centre[1]) * U.Tile[1];
            for (int C = 0; C < 2; C++) U.Scroll[C] = L.Scroll[C] * U.Tile[C];

            M.Surface.Albedo = { Image(ColorMap1), 0, false }, M.Surface.Normal = { Image(NormalMap1), 0, false };
            M.Surface.NormalEnc = Materials::NormalEncoding::Oct;
            M.Surface.Specular = { Image(SpecularMap1), 0, false }, M.Surface.Occlusion = { Image(SpecOcclusionMap1), 0, false };
            M.Stack.Through = { Image(ColorMap1), 3, false };

            if (const int Cells = Camo->value("columns", 1) * Camo->value("rows", 1); Cells > 1)
            {
                U.Columns = Camo->value("columns", 1), U.Rows = Camo->value("rows", 1), U.FrameTime = 0, U.CellsFade = true;
                const Json First{ { "period", 0 }, { "keys", Json::array({ Json::array({ 0, 0 }) }) } };
                M.Tracks.push_back(TrackOf(Camo->contains("frame") ? Camo->at("frame") : First, ValueTrack::Target::Frame, (float)Cells));
                if (Camo->contains("driven_by")) M.Unread.push_back("its cell follows the kills made: shown with none");
            }
            if (const auto Light = Camo->find("light"); Light != Camo->end() && L.Emits > 0 && !Image(EmissiveMap1).empty())
            {
                Materials::GlowLayer G;
                G.Image = { Image(EmissiveMap1), 0, false }, G.Brightness = L.Emits;
                M.Glow.push_back(std::move(G));
                M.Tracks.push_back(TrackOf(*Light, ValueTrack::Target::Emission, 1));
            }
            return M;
        }

        std::shared_ptr<const Json> Camo;
        std::string Display;
        std::function<std::string(const std::string&)> Of;
    };
}

bool IsCamo(const std::string& Material) { return Material.rfind("camo_", 0) == 0 && Digits(Material, 5); }
bool Takes(const std::string& Model)
{
    const std::string M = Lower(Model);
    return M.ends_with("_camo") && (M.rfind("weapon_", 0) == 0 || M.rfind("attachment_", 0) == 0);
}

const Facts& Read(const std::string& Folder)
{
    static std::mutex Lock;
    static std::map<std::string, Facts> Done;
    const std::lock_guard<std::mutex> Hold(Lock);
    if (const auto It = Done.find(Folder); It != Done.end()) return It->second;
    Facts& Out = Done[Folder];
    namespace fs = std::filesystem;
    std::error_code Ec;
    std::vector<std::string> Paths;
    if (const fs::path P = fs::path(Folder) / "common_core_mp.ff"; fs::exists(P, Ec)) Paths.push_back(P.string());
    // the table is in every language's code_post_gfx (french\fra_code_post_gfx.ff)
    for (const auto& D : fs::directory_iterator(Folder, Ec))
    {
        if (!D.is_directory(Ec)) continue;
        const auto Table = [&] {
            for (const auto& F : fs::directory_iterator(D.path(), Ec))
                if (const std::string N = Lower(F.path().filename().string()); N.size() == 20 && N.ends_with("_code_post_gfx.ff")) return F.path().string();
            return std::string();
        }();
        if (Table.empty()) continue;
        Paths.push_back(Table);
        break;
    }
    std::string Error;
    const auto* Loaded = ExportWriters::ZoneProfile("iw7", Error);
    if (Loaded == nullptr || Paths.empty()) return Out;
    AppLog::Timer T("what moves the camos");
    IwBeside::Set Zones;
    std::map<std::string, size_t> Loads;
    Zones.Load(Paths, *Loaded, 1ull << 44, Loads);
    const Reader R{ Zones };
    R.Each("scriptable", [&](uint64_t A) { Parts(R, R.Get<uint64_t>(A + 0x20), R.Get<uint32_t>(A + 0x18), 0, Out.Moves); });
    R.Each("stringtable", [&](uint64_t A) {
        if (R.Text(R.Get<uint64_t>(A)) == "mp/camotable.csv") Table(R, A, Out.Rows);
    });
    Out.Counts["camo_table_rows"] = Out.Rows.size(), Out.Counts["camo_states_read"] = Out.Moves.size();
    return Out;
}

Json Describe(const XMaterial_t& Camo, const Facts& F)
{
    Json J;
    J["name"] = Camo.MaterialName;
    Json Images = Json::array();
    for (const auto& I : Camo.Images)
        for (const auto& [Semantic, Use] : Uses)
            if (I.SemanticHash == Semantic)
            {
                std::string Name = I.ImageName;
                if (!Name.empty() && Name[0] == ',') Name.erase(0, 1);
                if (!Name.empty() && Name[0] != '$') Images.push_back({ { "usage", Use }, { "semantic", std::format("{:08x}", Semantic) }, { "image", Name } });
            }
    J["images"] = std::move(Images);
    for (const auto* Of : { &F.Rows, &F.Moves })
        if (const auto It = Of->find(Lower(Camo.MaterialName)); It != Of->end())
            for (const auto& [K, V] : It->second.items()) J[K] = V;
    return J;
}

void Asks(const std::string& Camo, std::vector<DiskGame::IDiskZone::LabelAsk>& Out)
{
    Out.push_back({ { DiskGame::Kind::Camo, Camo }, "name", { "LUA_MENU_" + Camo }, { "code_post_gfx" } });
}

// Material (0x118): its constants {u32 name's hash, 12 letters, f32[4]}, their count u8 0x31, at the pointer at 0x48;
// its images {u32 slot's hash, image 8}, their count u8 0x30, at 0x40
std::string Places(const ByteView& Zone, int64_t Material, const std::function<int64_t(int64_t Field)>& To)
{
    const int64_t Constants = To(Material + 0x48), Images = To(Material + 0x40);
    const int64_t Count = At<uint8_t>(Zone, Material + 0x31), Slots = At<uint8_t>(Zone, Material + 0x30);
    if (Constants < 0 || Images < 0 || Constants + 32 * Count > (int64_t)Zone.size() || Images + 16 * Slots > (int64_t)Zone.size()) return std::string();
    bool Second = false;
    for (int64_t K = 0; K < Slots; K++) Second = Second || At<uint32_t>(Zone, Images + 16 * K) == ColorMap1;
    if (!Second) return std::string();
    const auto Four = [&](uint32_t Name) {
        std::array<float, 4> V{};
        for (int64_t K = 0; K < Count; K++)
            if (At<uint32_t>(Zone, Constants + 32 * K) == Name) V = At<std::array<float, 4>>(Zone, Constants + 32 * K + 16);
        return V;
    };
    const auto Tile = Four(TileScroll), Angle = Four(Turn), Emits = Four(Emission);
    if (Tile[0] == 0 && Tile[1] == 0) return std::string();
    return std::format("{} {} {} {} {} {} {} {} {}", Tile[0], Tile[1], Tile[2], Tile[3], Angle[0], Angle[1], Angle[2], Angle[3], Emits[0]);
}

IwCamoBook::Maker Wears(std::function<std::string(const std::string& Material)> Of)
{
    IwCamoBook::Maker M;
    // what moves a camo there: its scroll, its turn, the light it lets through
    M.Takes = [Of](const Materials::Source& Base) {
        if (!TakenBy(Base)) return std::string();
        const Laying L(Of ? Of(Base.Name) : std::string());
        return std::format("{:d}{:d}{:d}", L.Scroll[0] * L.Tile[0] != 0 || L.Scroll[1] * L.Tile[1] != 0, L.Rate != 0, L.Emits > 0);
    };
    M.Make = [Of = std::move(Of)](std::shared_ptr<const Json> Camo, std::string Display) -> std::shared_ptr<const Materials::ICamo> {
        return std::make_shared<Wear>(std::move(Camo), std::move(Display), Of);
    };
    M.Suits = [](const std::string& Model, const Json&) { return Takes(Model); };
    return M;
}
}
