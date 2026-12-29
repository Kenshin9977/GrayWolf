#include "stdafx.h"

#include "MapRadiantCheck.h"

#include "ExportNaming.h"
#include "MapRadiantPlanes.h"

#include <cmath>
#include <cstdlib>
#include <map>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Maps
{
namespace
{
    using Point = std::array<float, 3>;
    struct PointHash
    {
        size_t operator()(const Point& P) const
        {
            size_t H = 0;
            for (const float V : P) H = H * 1000003 ^ std::hash<float>{}(V == 0 ? 0.0f : V);
            return H;
        }
    };

    std::string_view Trim(std::string_view S)
    {
        const size_t A = S.find_first_not_of(" \t\r"), B = S.find_last_not_of(" \t\r");
        return A == std::string_view::npos ? std::string_view() : S.substr(A, B - A + 1);
    }

    // Count numbers from C on; C left behind them
    bool Numbers(const char*& C, float* To, int Count)
    {
        for (int I = 0; I < Count; I++)
        {
            char* Next = nullptr;
            To[I] = std::strtof(C, &Next);
            if (Next == C) return false;
            C = Next;
        }
        return true;
    }

    // tools: a side of one draws nothing (caulk is drawn to the compiler: it has a surface)
    bool Undrawn(std::string_view Material)
    {
        return Material.starts_with("clip") || Material == "umbra_volume" || Material == "sky" || Material.starts_with("trigger");
    }

    struct BrushText
    {
        size_t Sides = 0, Drawn = 0;
        bool Clip = true, Sky = false, Umbra = false, NoPlane = false;
    };

    struct Totals
    {
        size_t Entities = 0, StaticModels = 0, Decals = 0, FixedBrushModels = 0;
        size_t Brushes = 0, MostSides = 0, Drawn = 0, Structural = 0, SkyBrushes = 0, UmbraBrushes = 0, NoPlane = 0;
        size_t Patches = 0, BadPatches = 0, Triangles = 0;
        size_t NoModel = 0, BadScale = 0, NoMaterial = 0, LongName = 0;
        std::unordered_set<Point, PointHash> Corners;
        std::unordered_set<std::string> Materials, Exploders;
        std::map<std::string, size_t> Models;       // each model an entity names, lower case -> its first entity's line
        std::map<std::string, std::string> First;   // check -> where
    };

    class Reader
    {
    public:
        explicit Reader(const std::string& T) : Text(T) {}

        Totals Read()
        {
            for (size_t At = 0; At < Text.size();)
            {
                size_t End = Text.find('\n', At);
                if (End == std::string::npos) End = Text.size();
                Number++;
                Line(Trim(std::string_view(Text).substr(At, End - At)));
                At = End + 1;
            }
            return std::move(T);
        }

    private:
        const std::string& Text;
        Totals T;
        size_t Number = 0;
        int Depth = 0;
        std::unordered_map<std::string, std::string> Keys;
        size_t EntityBrushes = 0;
        BrushText B;
        // a patch: its header's next line, its contents, its rows
        enum class In { Brush, Header, Size, Rows } State = In::Brush;
        bool Collides = true;
        size_t Width = 0, Height = 0;
        std::vector<Point> Row, Above;

        void Blame(const char* Check) { T.First.try_emplace(Check, "line " + std::to_string(Number)); }

        void Line(std::string_view S)
        {
            if (S.empty() || S.starts_with("//")) return;
            if (S == "{")
            {
                if (++Depth == 1) Keys.clear(), EntityBrushes = 0;
                else if (Depth == 2) B = {}, State = In::Brush, Collides = true, Row.clear(), Above.clear();
                return;
            }
            if (S == "}")
            {
                if (Depth == 2) CloseBlock();
                else if (Depth == 1) CloseEntity();
                Depth--;
                return;
            }
            if (Depth == 1) Key(S);
            else if (Depth == 2) BlockLine(S);
            else if (Depth == 3) PatchLine(S);
        }

        void Key(std::string_view S)
        {
            const size_t A = S.find('"', 1), C = S.find('"', A + 1), D = S.rfind('"');
            if (S[0] == '"' && C != std::string_view::npos && D > C) Keys[std::string(S.substr(1, A - 1))] = S.substr(C + 1, D - C - 1);
        }

        void BlockLine(std::string_view S)
        {
            if (S == "mesh" || S == "curve") { State = In::Header; return; }
            if (S[0] != '(') return;
            const char* C = S.data();
            Point P[3];
            for (Point& Q : P)
            {
                while (*C == ' ' || *C == '(') C++;
                if (!Numbers(C, Q.data(), 3)) return;
                while (*C == ' ' || *C == ')') C++;
            }
            const std::string_view Rest(C, S.data() + S.size() - C);
            const std::string_view Material = Rest.substr(0, Rest.find(' '));
            T.Materials.emplace(Material);
            B.Sides++;
            B.Drawn += !Undrawn(Material);
            B.Clip = B.Clip && Undrawn(Material);
            B.Sky = B.Sky || Material == "sky";
            B.Umbra = B.Umbra || Material == "umbra_volume";
            double N[3], U[3], V[3];
            for (int K = 0; K < 3; K++) U[K] = (double)P[0][K] - P[1][K], V[K] = (double)P[2][K] - P[1][K];
            for (int K = 0; K < 3; K++) N[K] = U[(K + 1) % 3] * V[(K + 2) % 3] - U[(K + 2) % 3] * V[(K + 1) % 3];
            if (N[0] * N[0] + N[1] * N[1] + N[2] * N[2] < 1e-12) B.NoPlane = true;
        }

        void PatchLine(std::string_view S)
        {
            if (State == In::Header)
            {
                if (S.starts_with("contents ")) { Collides = S.find("nonColliding") == std::string_view::npos; return; }
                if (S.starts_with("toolFlags ")) return;
                T.Materials.emplace(S);
                State = In::Size;
                return;
            }
            if (State == In::Size)
            {
                // the lightmap's, a smoothing's; then "<rows> <columns> 16 8"
                float Two[2];
                const char* C = S.data();
                if (S[0] < '0' || S[0] > '9' || !Numbers(C, Two, 2)) return;
                Height = (size_t)Two[0], Width = (size_t)Two[1];
                if (Width < 2 || Height < 2 || Width > 128 || Height > 128) T.BadPatches++, Blame("patch_size");
                State = In::Rows;
                return;
            }
            if (S == "(") Row.clear();
            else if (S == ")")
            {
                if (Collides && Above.size() == Row.size())
                    for (size_t I = 0; I + 1 < Row.size(); I++)
                        T.Triangles += Area(Above[I], Above[I + 1], Row[I]) + Area(Above[I + 1], Row[I + 1], Row[I]);
                Above.swap(Row);
            }
            else if (S.starts_with("v "))
            {
                Point P;
                const char* C = S.data() + 2;
                if (!Numbers(C, P.data(), 3)) return;
                Row.push_back(P);
                if (Collides) T.Corners.insert(P);
            }
        }

        static bool Area(const Point& A, const Point& C, const Point& D) { return A != C && C != D && A != D; }

        void CloseBlock()
        {
            if (State != In::Brush) { T.Patches++; return; }
            if (!B.Sides) return;
            EntityBrushes++;
            T.Brushes++;
            T.Drawn += B.Drawn;
            T.SkyBrushes += B.Sky;
            T.UmbraBrushes += B.Umbra;
            if (!B.Clip) T.Structural += B.Sides;
            if (B.NoPlane) T.NoPlane++, Blame("degenerate_planes");
            if (B.Sides > T.MostSides)
            {
                T.MostSides = B.Sides;
                T.First["brush_sides_of_one"] = "line " + std::to_string(Number);
            }
        }

        const std::string& Of(const char* Key)
        {
            static const std::string None;
            const auto It = Keys.find(Key);
            return It == Keys.end() ? None : It->second;
        }

        void CloseEntity()
        {
            T.Entities++;
            const std::string& Class = Of("classname");
            const std::string& Model = Of("model");
            if (const std::string& Exploder = Of("script_exploder"); !Exploder.empty()) T.Exploders.insert(Exploder);
            if (Class == "misc_model") T.StaticModels++;
            // ("*<n>" is a brush model of the compiler's own, no asset)
            if ((Class == "misc_model" || Class == "script_model" || Class == "misc_prefab") && (Model.empty() || Model[0] == '*'))
                T.NoModel++, Blame("models_unassigned");
            // (those the linker reads: a script_struct's, a spawner's or a zbarrier's model is only a key to it)
            if ((Class == "misc_model" || Class == "script_model" || Class == "dyn_model") && !Model.empty() && Model[0] != '*') T.Models.try_emplace(ExportNaming::Lower(Model), Number);
            if (const auto It = Keys.find("modelscale"); It != Keys.end() && std::atof(It->second.c_str()) <= 0) T.BadScale++, Blame("model_scale");
            if (Class == "misc_volume_decal")
            {
                T.Decals++;
                if (Of("modeloverridematerial").empty()) T.NoMaterial++, Blame("volume_decal_material");
                if (Of("modeloverridematerial").size() >= 64 || Of("targetname").size() >= 32) T.LongName++, Blame("volume_decal_names");
            }
            if (EntityBrushes && Class != "worldspawn" && Class != "func_group" && !Class.starts_with("trigger")) T.FixedBrushModels++;
        }
    };
}

MapCheck CheckModels(const std::string& MapText, const std::unordered_set<std::string>& Known)
{
    MapCheck Out{ "models_missing" };
    constexpr size_t Named = 20;
    for (const auto& [Model, Line] : Reader(MapText).Read().Models)
    {
        if (Known.contains(Model)) continue;
        if (++Out.Count <= Named) Out.Where += (Out.Where.empty() ? "" : ", ") + Model + " line " + std::to_string(Line);
    }
    if (!Out.Count) return Out;
    if (Out.Count > Named) Out.Where += ", and " + std::to_string(Out.Count - Named) + " more";
    Out.State = MapCheck::Level::Warning;
    Out.Message = "the linker: xmodel is missing (the Mod Tools do not have it; --target bo3-modtools exports it with the map)";
    return Out;
}

std::vector<MapCheck> CheckMap(const std::string& MapText)
{
    using Level = MapCheck::Level;
    const Totals T = Reader(MapText).Read();
    const PlaneCount P = CountPlanes(MapText);
    std::vector<MapCheck> Out;
    const auto Where = [&](const char* Name) {
        const auto It = T.First.find(Name);
        return It == T.First.end() ? std::string() : It->second;
    };
    const auto Most = [&](const char* Name, size_t Count, size_t Limit, const char* Message, Level Past = Level::Error) {
        const bool Over = Count > Limit;
        Out.push_back({ Name, Count, Limit, Over ? Past : Level::Ok, Over ? Message : "", Over ? Where(Name) : "" });
    };
    const auto None = [&](const char* Name, size_t Count, const char* Message) { Most(Name, Count, 0, Message); };

    // (counted 0.1 to 1.6 % high: IW's mp_flip, 656,978 here, compiles)
    Most("plane_slots", P.Slots, 0xa0000, "MAX_MAP_PLANES_COMPILE", P.Slots > 0xa0000 * 1.016 ? Level::Error : Level::Warning);
    // (written planes are fewer: the BSP keeps those it uses)
    Most("side_planes", P.SidePlanes, 0x20000, "MAX_MAP_PLANES", Level::Warning);
    Most("brushes", T.Brushes, 0xffff, "the linker keeps a map's brushes in 16 bits (CMod_LoadBrushes)");
    Most("collision_brush_sides", P.CollisionSides, 0xa0000, "MAX_MAP_BRUSHSIDES");
    Most("brush_sides_of_one", T.MostSides, 60, "Radiant: too many sides");
    // points one float apart: the compiler goes on without that side
    Most("degenerate_planes", T.NoPlane, 0, "degenerate plane", Level::Warning);
    // hidden sides take no surface: over the limit on paper may still pass (zm_zod: 405,920 sides on
    // paper, 263,000 to 293,000 in the compiler)
    Most("draw_surfaces", T.Drawn + T.Patches, 0x60000, "MAX_MAP_DRAW_SURFS (sides hidden by other brushes are counted too)", Level::Warning);
    Most("patch_size", T.BadPatches, 0, "ParsePatch: bad size");
    // The Giant: 113,084 counted, 112,802 written
    Most("patch_collision_vertices", T.Corners.size(), 0x40000, "max curve/terrain collision vertices exceeded");
    // (MAX_MAP_COLLISIONINDS, 0xc0000, counts a partition's distinct corners, not three a triangle:
    // the game's own zm_zod has 274,229 triangles)
    Most("patch_collision_triangles", T.Triangles, 0x80000, "max curve/terrain collision triangles exceeded");
    // An umbra_volume brush keeps every brush but the sky's out of the BSP; without one every side
    // that is not clip may split it (nodes measured up to 1.6 a structural side)
    if (T.UmbraBrushes)
        Out.push_back({ "sky_brushes", T.SkyBrushes, 1, T.SkyBrushes ? Level::Ok : Level::Error,
                        T.SkyBrushes ? "" : "This map does not have a skybox. When an Umbra brush is present the map must be sealed by an outer skybox.", "" });
    else
        Most("structural_sides", T.Structural, (size_t)(0x8000 / 1.6), "MAX_MAP_NODES: no umbra_volume brush, every brush splits the BSP", Level::Warning);
    Most("entities", T.Entities, 0x20000, "MAX_MAP_ENTITIES");
    Most("static_models", T.StaticModels, 0xffff, "Exceeded static map models");
    None("models_unassigned", T.NoModel, "no model assigned");
    None("model_scale", T.BadScale, "invalid modelscale value");
    Most("brush_models", T.FixedBrushModels, 0x400, "Too many non dyn entity brush models (those that move are counted too)", Level::Warning);
    Most("materials", T.Materials.size(), 0x2dff, "MAX_MAP_MATERIALS");
    Most("exploders", T.Exploders.size(), 0x100, "Radiant: this map will fail to link");
    Most("volume_decals", T.Decals, 0x800, "Map has too many volume decals");
    None("volume_decal_material", T.NoMaterial, "volume decal missing 'modeloverridematerial' key");
    None("volume_decal_names", T.LongName, "volume decal: material (64) or targetname (32) too long");
    return Out;
}
}
