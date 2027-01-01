#include "stdafx.h"

#include "MapRadiantRebuild.h"

#include "MapCompile/MapRadiantDecals.h"
#include "MapPatchCurve.h"

#include "ExportNaming.h"
#include "MapRadiantGeometry.h"
#include "MapRadiantWriter.h"
#include "ParallelFor.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>

namespace Maps
{
namespace
{
    using namespace RadiantGeometry;

    // the contents bits the source's words set, as the map compiler's own (the tools' GDT entries)
    constexpr uint32_t Solid = 0x1, NonColliding = 0x4, Glass = 0x10, WeaponClip = 0x2080, UmbraTarget = 0x80000, Blocking = 0x10000 | 0x20000 | 0x400000,
                       NotKept = 0x88000000;

    constexpr double Slight = 0.04;       // a plane cutting off less is left out of a brush
    constexpr double SameSize = 1.0;      // how far a brush's bounds may move for it
    constexpr double Sheet = 0.1;         // a collision triangle this close to a patch's plane is the patch's own
    constexpr double Inset = 4.0;         // a curve's collision runs this far inside it at most, coarser than it is drawn
    constexpr int Counted = 1000000;      // a face already counted among those other sides draw
    constexpr double SharedArea = 0.05;   // what else may lie on a face drawn (square units)
    constexpr double Speck = 0.02;        // a piece of triangle thinner is not written

    bool ToolName(const std::string& Lower) { return RadiantTool(Lower) || Lower.find("_clip") != std::string::npos; }

    // The parts of convex W outside the convex Face (both on the plane of normal N, Face
    // counter-clockwise about it), added to Out; the area inside
    double CutOut(std::vector<V3> W, const std::vector<V3>& Face, const V3& N, std::vector<std::vector<V3>>& Out)
    {
        for (size_t K = 0; K < Face.size() && W.size() >= 3; K++)
        {
            const V3 E = Cross(Sub(Face[(K + 1) % Face.size()], Face[K]), N);
            const double L = Length(E);
            if (L < 1e-9) continue;
            const V3 Outward = Mul(E, 1.0 / L);
            const double D = Dot(Outward, Face[K]);
            std::vector<V3> Outside = Clip(W, Mul(Outward, -1), -D, 1e-6);
            if (Outside.size() >= 3 && Thinness(Outside) > Speck / 4) Out.push_back(std::move(Outside));
            W = Clip(W, Outward, D, 1e-6);
        }
        return W.size() >= 3 ? Area(W) : 0;
    }

    // The area of side I's face: its plane cut by the other sides'
    double SideArea(const std::vector<BrushSide>& Sides, size_t I)
    {
        const auto Normal = [&](size_t J) { return V3{ Sides[J].Normal[0], Sides[J].Normal[1], Sides[J].Normal[2] }; };
        constexpr double Far = 200000;
        const V3 N = Normal(I);
        V3 U = Cross(N, std::fabs(N[2]) < 0.7 ? V3{ 0, 0, 1 } : V3{ 1, 0, 0 });
        U = Mul(U, Far / (std::max)(Length(U), 1e-12));
        const V3 V = Cross(N, U), O = Mul(N, Sides[I].Dist);
        std::vector<V3> W = { Add(Add(O, U), V), Add(Sub(V3(O), U), V), Sub(Sub(O, U), V), Sub(Add(O, U), V) };
        for (size_t J = 0; J < Sides.size() && W.size() >= 3; J++)
            if (J != I) W = Clip(W, Normal(J), Sides[J].Dist, 1e-4);
        return W.size() >= 3 ? Area(W) : 0;
    }

    // triangles found by a point near them: each in the cells of Side units its bounds reach
    class Near
    {
    public:
        explicit Near(double Margin) : Room(Margin) {}
        void Add(uint32_t Number, const V3 (&P)[3])
        {
            int64_t Lo[3], Hi[3];
            for (int A = 0; A < 3; A++)
            {
                Lo[A] = At((std::min)({ P[0][A], P[1][A], P[2][A] }) - Room);
                Hi[A] = At((std::max)({ P[0][A], P[1][A], P[2][A] }) + Room);
            }
            if ((double)(Hi[0] - Lo[0] + 1) * (double)(Hi[1] - Lo[1] + 1) * (double)(Hi[2] - Lo[2] + 1) > 20000)
            {
                Large.push_back(Number);
                return;
            }
            const V3 N = Cross(Sub(P[1], P[0]), Sub(P[2], P[0]));
            const double L = (std::max)(Length(N), 1e-12), D = Dot(N, P[0]) / L;
            const double Reach = (std::fabs(N[0]) + std::fabs(N[1]) + std::fabs(N[2])) / L * Side / 2 + Room;
            for (int64_t X = Lo[0]; X <= Hi[0]; X++)
                for (int64_t Y = Lo[1]; Y <= Hi[1]; Y++)
                    for (int64_t Z = Lo[2]; Z <= Hi[2]; Z++)
                        if (std::fabs((N[0] * ((double)X + 0.5) + N[1] * ((double)Y + 0.5) + N[2] * ((double)Z + 0.5)) * Side / L - D) <= Reach)
                            Cells[CellKey(X, Y, Z)].push_back(Number);
        }
        template <class F>
        void Each(const V3& P, const F& Fn) const
        {
            if (const auto It = Cells.find(CellKey(At(P[0]), At(P[1]), At(P[2]))); It != Cells.end())
                for (const uint32_t I : It->second) Fn(I);
            for (const uint32_t I : Large) Fn(I);
        }

    private:
        static constexpr double Side = 64;
        double Room;
        std::unordered_map<uint64_t, std::vector<uint32_t>> Cells;
        std::vector<uint32_t> Large;
        static int64_t At(double V) { return (int64_t)std::floor(V / Side); }
    };

    // P's place on triangle T's plane as weights of its corners 1 and 2; false off the triangle by more than Past units
    bool Over(const V3& P, const V3 (&T)[3], double Past, double& U, double& V)
    {
        const V3 E1 = Sub(T[1], T[0]), E2 = Sub(T[2], T[0]), D = Sub(P, T[0]), N = Cross(E1, E2);
        const double L2 = Dot(N, N);
        if (L2 < 1e-12) return false;
        U = Dot(Cross(D, E2), N) / L2, V = Dot(Cross(E1, D), N) / L2;
        const double Height = std::sqrt(L2) / (std::max)({ Length(E1), Length(E2), Length(Sub(E2, E1)) });
        const double Give = (std::min)(Past / (std::max)(Height, 1e-9), 0.5);
        return U >= -Give && V >= -Give && U + V <= 1 + Give;
    }
}

const WorldSurface* WorldRebuild::Told(const MapScene& Scene, const Surface& S, size_t K)
{
    if (S.Sources.size() * 3 != S.Indices.size() || K >= S.Sources.size() || S.Sources[K] >= Scene.WorldSurfaces.size()) return nullptr;
    return &Scene.WorldSurfaces[S.Sources[K]];
}

WorldRebuild::WorldRebuild(const MapScene& From) : Scene(From)
{
    // the tools of the clip map's list, by their flags; two of the same flags: neither, but the plainest name's
    const Collision& C = Scene.Collision;
    for (size_t I = 0; I < C.Materials.size() && I < C.MaterialSurfaces.size(); I++)
    {
        const std::string Name = ExportNaming::Lower(C.Materials[I].first);
        if (!ToolName(Name)) continue;
        const auto [It, New] = Tools.emplace(std::make_pair(C.MaterialSurfaces[I], C.Materials[I].second & ~NotKept), Name);
        if (!New && Name.size() < It->second.size()) It->second = Name;
    }
}

static Brush CleanBrush(const Brush& B, char& Whole)
{
    const std::vector<BrushFace> Before = BrushFaces(B, 0.0), After = BrushFaces(B, Slight);
    if (After.size() < 4) return B;
    const auto Bounds = [](const std::vector<BrushFace>& Of, V3& Lo, V3& Hi) {
        Lo = { 1e300, 1e300, 1e300 }, Hi = { -1e300, -1e300, -1e300 };
        for (const BrushFace& F : Of)
            for (const V3& P : F.Points)
                for (int A = 0; A < 3; A++) Lo[A] = (std::min)(Lo[A], P[A]), Hi[A] = (std::max)(Hi[A], P[A]);
    };
    V3 Lo, Hi, Lo2, Hi2;
    Bounds(Before, Lo, Hi), Bounds(After, Lo2, Hi2);
    for (int A = 0; A < 3; A++)
        if (std::fabs(Lo[A] - Lo2[A]) > SameSize || std::fabs(Hi[A] - Hi2[A]) > SameSize)
        {
            Whole = 1;
            return B;
        }
    Brush Out = B;
    Out.Sides.clear();
    for (const BrushFace& F : After) Out.Sides.push_back(B.Sides[F.Side]);
    return Out;
}

std::vector<Brush> WorldRebuild::Clean(const std::vector<Brush>& Brushes, RebuildStats& Stats) const
{
    std::vector<Brush> Out(Brushes.size());
    std::vector<char> Whole(Brushes.size(), 0);
    struct None {};
    ParallelFor<None>(Brushes.size(), 64, [&](size_t I, None&) { Out[I] = CleanBrush(Brushes[I], Whole[I]); });
    for (size_t I = 0; I < Out.size(); I++) Stats.SidesDropped += Brushes[I].Sides.size() - Out[I].Sides.size(), Stats.BrushesKeptWhole += Whole[I];
    return Out;
}

bool WorldRebuild::Drawn(uint32_t Contents)
{
    const uint32_t C = Contents & ~(NotKept | UmbraTarget);
    return (C & Solid) || C == WeaponClip || C == (WeaponClip | Glass) || C == Glass || C == NonColliding;
}

std::string WorldRebuild::ContentsLine(uint32_t Contents)
{
    std::string Line;
    if ((Contents & ~NotKept) == NonColliding) return "nonColliding";
    if (!(Contents & Solid) && (Contents & WeaponClip) == WeaponClip && !(Contents & Blocking)) Line = "weaponClip detail";
    if (Contents & UmbraTarget) Line += Line.empty() ? "detail umbraTarget" : " umbraTarget";
    return Line;
}

std::string WorldRebuild::Tool(const Brush& B, const BrushSide& S) const
{
    for (const uint32_t C : { S.Contents, B.Contents })
        if (const auto It = Tools.find({ S.Surface, C & ~NotKept }); It != Tools.end()) return It->second;
    return std::string();
}

bool WorldRebuild::Texture(DrawnWorld& Drawn, const std::vector<Face>& Faces, std::vector<SideTexture>& Out, RadiantTextureStats& Counts,
                           RebuildStats& Stats, const Progress& Tick)
{
    Out.assign(Faces.size(), SideTexture());
    Stats.Faces += Faces.size();
    std::vector<std::vector<DrawnWorld::SideFit>> Fits(Faces.size());
    std::vector<RadiantTextureStats> Of(Faces.size());
    if (!ParallelFor<DrawnWorld::Scratch>(Faces.size(), 64, [&](size_t I, DrawnWorld::Scratch& Mine) {
            Fits[I] = Drawn.Fits(Faces[I].Points, Faces[I].N, Faces[I].D, Faces[I].Read, 0, Of[I], Mine);
        }, Tick))
        return false;
    for (const RadiantTextureStats& S : Of) Add(Counts, S);
    // the fullest first: a side lying on another's by chance finds the triangles gone
    struct Choice
    {
        int Share;   // in hundredths
        size_t Face, Fit;
    };
    std::vector<Choice> Order;
    for (size_t I = 0; I < Fits.size(); I++)
        for (size_t F = 0; F < Fits[I].size(); F++) Order.push_back({ (int)std::lround(Fits[I][F].Share * 100), I, F });
    std::stable_sort(Order.begin(), Order.end(), [](const Choice& A, const Choice& B) { return A.Share > B.Share; });
    std::vector<std::vector<V3>> Pieces;
    // the hundredths of a face other sides draw: a pane's frame, the pane drawn by smaller brushes on the
    // same plane (zm_factory's warehouse windows), must not have the whole face drawn over the glass
    std::vector<int> Others(Faces.size(), 0);
    for (const Choice& C : Order)
    {
        if (!Out[C.Face].Material.empty()) continue;
        if (Others[C.Face] > C.Share)
        {
            Stats.FacesOthers += Others[C.Face] < Counted;
            Others[C.Face] = Counted;
            continue;
        }
        const DrawnWorld::SideFit& Fit = Fits[C.Face][C.Fit];
        const Face& F = Faces[C.Face];
        // What else is drawn there and stays a patch, decals aside (lifted off): on one plane cod2map cuts the
        // two against each other and their slivers stop it (tris_mergeconcave.cpp: zm_island, 9,146 faces)
        double Shared = 0;
        for (const auto& [Number, Inside] : Fit.Beside)
        {
            const DrawnWorld::Place T = Drawn.Triangle(Number);
            const WorldSurface* Was = Told(Scene, Scene.Objects[T.Object].Surfaces[T.Surf], T.K);
            if (Was && Was->Was == WorldSurface::Kind::Decal) continue;
            const auto It = Left.find({ T.Object, T.Surf, T.K });
            Pieces.clear();
            if (It == Left.end()) Shared += Inside;
            else
                for (const std::vector<V3>& W : It->second) Shared += CutOut(W, F.Points, F.N, Pieces);
        }
        if (Shared > SharedArea)
        {
            Stats.FacesShared++;
            continue;
        }
        // what it would draw that no side draws yet
        std::vector<std::pair<std::array<uint32_t, 3>, std::vector<std::vector<V3>>>> Now;
        double New = 0, All = 0;
        for (const uint32_t Number : Fit.Triangles)
        {
            const DrawnWorld::Place T = Drawn.Triangle(Number);
            const std::array<uint32_t, 3> Key = { T.Object, T.Surf, T.K };
            const auto On = [&F](V3 P) { return Sub(P, Mul(F.N, Dot(F.N, P) - F.D)); };
            const std::vector<V3> Whole = { On(T.P[0]), On(T.P[1]), On(T.P[2]) };
            Pieces.clear();
            All += CutOut(Whole, F.Points, F.N, Pieces);
            const auto It = Left.find(Key);
            if (It != Left.end())
            {
                Pieces.clear();
                double In = 0;
                for (const std::vector<V3>& W : It->second) In += CutOut(W, F.Points, F.N, Pieces);
                New += In;
            }
            else
            {
                Pieces.clear();
                New += CutOut(Whole, F.Points, F.N, Pieces);
            }
            Now.emplace_back(Key, Pieces);
        }
        if (New <= 0.05 * All || New < 1e-3)
        {
            Others[C.Face] += C.Share;
            continue;
        }
        // a part another side draws already: drawn twice as well, what is new there a patch
        if (All - New > (std::max)(SharedArea, 1e-6 * All))
        {
            Stats.FacesShared++;
            continue;
        }
        for (auto& [Key, Rest] : Now) Left[Key] = std::move(Rest);
        Out[C.Face] = Fit.Texture;
        Stats.FacesDrawn++;
        double A[3] = { std::fabs(F.Read[0]), std::fabs(F.Read[1]), std::fabs(F.Read[2]) };
        std::sort(A, A + 3);
        Stats.FacesTied += A[2] != A[1] && A[2] - A[1] < 1e-6;   // (equal, as whole points give them, the rule decides)
    }
    return true;
}

namespace
{
    // Whether more than MostLeaning planes lean on one face of B, neither along it nor square to it: a flat
    // cone (zm_factory's barrel lids, 16 planes to one point) stops cod2map ("Winding point limit (64)
    // exceeded on brush face"). Compiled, 40 random brushes a class: no cone of 12 sides at any slope, some
    // of 14 and most of 20; prisms and round solids of 30 planes never.
    bool Cone(const Brush& B, const std::vector<BrushFace>& Faces)
    {
        constexpr size_t MostLeaning = 12;
        const auto Normal = [&](const BrushFace& F) {
            const V3 N = { B.Sides[F.Side].Normal[0], B.Sides[F.Side].Normal[1], B.Sides[F.Side].Normal[2] };
            return Mul(N, 1.0 / (std::max)(Length(N), 1e-9));
        };
        for (const BrushFace& F : Faces)
        {
            if (F.Points.size() <= MostLeaning) continue;
            size_t Leaning = 0;
            for (const BrushFace& O : Faces)
                if (const double C = std::fabs(Dot(Normal(F), Normal(O))); C > 0.02 && C < 0.9999) Leaning++;
            if (Leaning > MostLeaning) return true;
        }
        return false;
    }
}

std::vector<Brush> WorldRebuild::Uncollided(const DrawnWorld::SkipTest& Skip, RebuildStats& Stats) const
{
    constexpr double On = 0.05, Filled = 0.95;
    constexpr size_t MostCorners = 48, MostFaces = 32, MostAtPoint = 48;   // a brush's side, a brush: past them it is a mesh's, and the search has no end
    // ---- the flat faces: triangles of one material and plane, joined by their edges
    struct Flat
    {
        V3 N{};
        double D = 0, Area = 0;
        std::vector<int> Corners;   // points, each once
    };
    std::vector<V3> Points;
    std::map<std::array<int64_t, 3>, int> PointOf;
    struct Tri
    {
        std::array<int, 3> P;
        V3 N;
        double Area;
        const std::string* Material;
    };
    std::vector<Tri> Tris;
    for (size_t O = 0; O < Scene.Objects.size(); O++)
    {
        if (DrawnWorld::Owner(Scene.Objects[O].Name) != 0) continue;
        for (size_t Si = 0; Si < Scene.Objects[O].Surfaces.size(); Si++)
        {
            const Surface& S = Scene.Objects[O].Surfaces[Si];
            const bool Weights = Scene.LayerWeights(S.Material);
            for (size_t K = 0; K * 3 + 2 < S.Indices.size(); K++)
            {
                const WorldSurface* Of = Told(Scene, S, K);
                if (!Of || Of->Was != WorldSurface::Kind::BrushFace || Of->Collides || Left.count({ (uint32_t)O, (uint32_t)Si, (uint32_t)K }) || Skip(O, Si, K)) continue;
                const PatchTriangle T = DrawnPatch(S, K, Weights, 0);
                Tri R{};
                bool White = true;
                for (int J = 0; J < 3; J++)
                {
                    const V3& P = T.V[J].P;
                    const auto [It, New] = PointOf.emplace(std::array<int64_t, 3>{ std::llround(P[0] * 32), std::llround(P[1] * 32), std::llround(P[2] * 32) }, (int)Points.size());
                    if (New) Points.push_back(P);
                    R.P[J] = It->second;
                    for (const uint8_t C : T.V[J].C) White = White && C == 255;
                }
                R.N = Cross(Sub(T.V[1].P, T.V[0].P), Sub(T.V[2].P, T.V[0].P));
                const double L = Length(R.N);
                if (!White || L < 1e-3 || R.P[0] == R.P[1] || R.P[1] == R.P[2] || R.P[0] == R.P[2]) continue;
                R.N = Mul(R.N, 1.0 / L), R.Area = L / 2, R.Material = &S.Material;
                Tris.push_back(R);
            }
        }
    }
    std::map<std::pair<int, int>, std::vector<int>> Edges;
    for (size_t T = 0; T < Tris.size(); T++)
        for (int J = 0; J < 3; J++) Edges[{ Tris[T].P[J], Tris[T].P[(J + 1) % 3] }].push_back((int)T);
    std::vector<Flat> Faces;
    std::vector<int> FaceOf(Tris.size(), -1);
    for (size_t First = 0; First < Tris.size(); First++)
    {
        if (FaceOf[First] >= 0) continue;
        Flat F;
        F.N = Tris[First].N, F.D = Dot(F.N, Points[(size_t)Tris[First].P[0]]);
        std::vector<int> Line = { (int)First };
        FaceOf[First] = (int)Faces.size();
        for (size_t At = 0; At < Line.size(); At++)
        {
            const Tri& T = Tris[(size_t)Line[At]];
            F.Area += T.Area;
            F.Corners.insert(F.Corners.end(), T.P.begin(), T.P.end());
            for (int J = 0; J < 3; J++)
                if (const auto It = Edges.find({ T.P[(J + 1) % 3], T.P[J] }); It != Edges.end())
                    for (const int U : It->second)
                    {
                        const Tri& Q = Tris[(size_t)U];
                        bool Same = FaceOf[(size_t)U] < 0 && Q.Material == T.Material && Dot(Q.N, F.N) > 0.99999;
                        for (const int P : Q.P) Same = Same && std::fabs(Dot(F.N, Points[(size_t)P]) - F.D) < On / 2;
                        if (Same) FaceOf[(size_t)U] = (int)Faces.size(), Line.push_back(U);
                    }
        }
        std::sort(F.Corners.begin(), F.Corners.end());
        F.Corners.erase(std::unique(F.Corners.begin(), F.Corners.end()), F.Corners.end());
        Faces.push_back(std::move(F));
    }
    // ---- grown into convex solids across shared corners, the largest faces first
    std::vector<std::vector<int>> AtPoint(Points.size());
    std::vector<char> Used(Faces.size(), 0);
    for (size_t F = 0; F < Faces.size(); F++)
        if (Faces[F].Corners.size() > MostCorners) Used[F] = 1;
        else
            for (const int P : Faces[F].Corners) AtPoint[(size_t)P].push_back((int)F);
    std::vector<size_t> Order(Faces.size());
    for (size_t I = 0; I < Order.size(); I++) Order[I] = I;
    std::stable_sort(Order.begin(), Order.end(), [&](size_t A, size_t B) { return Faces[A].Area > Faces[B].Area; });
    std::vector<size_t> Tried(Faces.size(), SIZE_MAX);   // the last seed a face was tried for: refused once, refused as the solid grows
    std::vector<Brush> Out;
    std::vector<int> Shared;
    const auto Behind = [&](const Flat& Plane, const Flat& Of) {
        for (const int P : Of.Corners)
            if (Dot(Plane.N, Points[(size_t)P]) - Plane.D > On) return false;
        return true;
    };
    for (const size_t First : Order)
    {
        if (Used[First]) continue;
        std::vector<int> Mine = { (int)First };
        for (size_t At = 0; At < Mine.size() && Mine.size() < MostFaces; At++)
        {
            Shared.clear();   // the faces at its corners: one met twice shares an edge
            for (const int P : Faces[(size_t)Mine[At]].Corners)
                if (AtPoint[(size_t)P].size() <= MostAtPoint) Shared.insert(Shared.end(), AtPoint[(size_t)P].begin(), AtPoint[(size_t)P].end());
            std::sort(Shared.begin(), Shared.end());
            for (size_t I = 1; I < Shared.size(); I++)
            {
                const int F = Shared[I];
                if (F != Shared[I - 1] || Used[(size_t)F] || Tried[(size_t)F] == First || F == (int)First || Mine.size() >= MostFaces) continue;
                Tried[(size_t)F] = First;
                bool Convex = true;
                for (const int M : Mine) Convex = Convex && Behind(Faces[(size_t)M], Faces[(size_t)F]) && Behind(Faces[(size_t)F], Faces[(size_t)M]);
                if (Convex) Mine.push_back(F);
            }
        }
        // its planes, then its bounds'
        Brush B;
        B.Contents = NonColliding;
        std::vector<double> Drawn;   // a plane's drawn area
        double Lo[3] = { 1e300, 1e300, 1e300 }, Hi[3] = { -1e300, -1e300, -1e300 };
        const auto Side = [&](const V3& N, double D, double Area) {
            for (size_t I = 0; I < B.Sides.size(); I++)
                if (Dot(N, V3{ B.Sides[I].Normal[0], B.Sides[I].Normal[1], B.Sides[I].Normal[2] }) > 0.99999 && std::fabs(B.Sides[I].Dist - D) < On)
                {
                    Drawn[I] += Area;
                    return;
                }
            BrushSide S;
            for (int A = 0; A < 3; A++) S.Normal[A] = (float)N[A];
            S.Dist = (float)D;
            B.Sides.push_back(S);
            Drawn.push_back(Area);
        };
        for (const int F : Mine)
        {
            Side(Faces[(size_t)F].N, Faces[(size_t)F].D, Faces[(size_t)F].Area);
            for (const int P : Faces[(size_t)F].Corners)
                for (int A = 0; A < 3; A++) Lo[A] = (std::min)(Lo[A], Points[(size_t)P][A]), Hi[A] = (std::max)(Hi[A], Points[(size_t)P][A]);
        }
        if (B.Sides.size() < 3) continue;
        const size_t Planes = B.Sides.size();
        for (int A = 0; A < 3; A++)
        {
            V3 N = { 0, 0, 0 };
            N[A] = 1, Side(N, Hi[A], 0);
            N[A] = -1, Side(N, -Lo[A], 0);
        }
        // nearly every seed is a mesh's and fails here at its first side
        bool Fills = true;
        for (size_t I = 0; I < Planes && Fills; I++)
        {
            const double Full = SideArea(B.Sides, I);
            Fills = Full > 0 && Drawn[I] >= Filled * Full;
        }
        if (!Fills) continue;
        const std::vector<BrushFace> Closed = BrushFaces(B);
        if (Closed.size() < 4) continue;
        for (const int F : Mine) Used[(size_t)F] = 1;
        if (Cone(B, Closed))   // left to the patches
        {
            Stats.ConesLeft++;
            continue;
        }
        Out.push_back(std::move(B));
    }
    Stats.BrushesUncollided += Out.size();
    return Out;
}

PatchTriangle DrawnPatch(const Surface& S, size_t K, bool Weights, uint32_t Group)
{
    PatchTriangle T;
    T.Group = Group;
    const int Turn[3] = { 0, 2, 1 };   // drawn clockwise seen from its front
    for (int J = 0; J < 3; J++)
    {
        const Vertex& V = S.Vertices[S.Indices[K * 3 + Turn[J]]];
        PatchCorner& C = T.V[J];
        for (int A = 0; A < 3; A++) C.P[A] = V.Pos[A], C.N[A] = V.Normal[A];
        C.Uv[0] = V.Uv[0], C.Uv[1] = V.Uv[1];
        const uint8_t* Colour = Tint(V, Weights);
        std::copy(Colour, Colour + 4, C.C);
    }
    return T;
}

bool WorldRebuild::Patches(DrawnWorld& Drawn, const DrawnWorld::SkipTest& Skip, std::vector<uint32_t>& Triangles, std::vector<uint32_t>& Materials,
                           size_t Most, const BridgeRoom& Room, std::vector<PatchGrid>& Out, std::vector<PatchLook>& Looks, RebuildStats& Stats, const Progress& Tick)
{
    // ---- the triangles left, whole or in pieces
    std::vector<PatchTriangle> Tris;
    std::vector<const WorldSurface*> Was;
    std::vector<const std::string*> Material;
    std::vector<std::array<size_t, 3>> Written;

    // ---- the decals: those over others, or too knotted for cod2map, the world's models draw; the others thinned
    {
        std::vector<DecalTriangle> Decals;
        std::vector<std::array<uint32_t, 3>> Of;
        std::map<std::string, uint32_t> Groups;
        for (size_t O = 0; O < Scene.Objects.size(); O++)
        {
            if (DrawnWorld::Owner(Scene.Objects[O].Name) != 0) continue;
            for (size_t Si = 0; Si < Scene.Objects[O].Surfaces.size(); Si++)
            {
                const Surface& S = Scene.Objects[O].Surfaces[Si];
                for (size_t K = 0; K * 3 + 2 < S.Indices.size(); K++)
                {
                    const WorldSurface* Told1 = Told(Scene, S, K);
                    if (!Told1 || Told1->DecalLayer.empty() || Skip(O, Si, K)) continue;
                    const uint32_t Group = Groups.emplace(S.Material, (uint32_t)Groups.size()).first->second;
                    Decals.push_back({ DrawnPatch(S, K, false, 0), Told1->LayersUnder, Group });
                    Of.push_back({ (uint32_t)O, (uint32_t)Si, (uint32_t)K });
                }
            }
        }
        const auto SurfaceOf = [&](size_t I) -> const Surface& { return Scene.Objects[Of[I][0]].Surfaces[Of[I][1]]; };
        const LaidDecals Laid = LayDecals(Decals, [&](size_t I) { return DrawnPatch(SurfaceOf(I), Of[I][2], Scene.LayerWeights(SurfaceOf(I).Material), 0); });
        Heaps.clear();
        for (size_t I = 0; I < Of.size(); I++)
            if (Laid.Levels[I] > 0) Heaps.emplace(Of[I], Laid.Levels[I]);
        Stats.DecalsHeaped = Laid.Heaped, Stats.DecalsKnotted += Laid.Knotted;
        for (const LaidDecals::Sheet& Sheet : Laid.Sheets)
        {
            Stats.DecalsLaid += Sheet.Of.size(), Stats.DecalsThinned += Sheet.Triangles.size(), Stats.OnPatches += Sheet.Of.size();
            const Surface& First = SurfaceOf(Sheet.Of[0]);
            const WorldSurface* Told1 = Told(Scene, First, Of[Sheet.Of[0]][2]);
            for (const PatchTriangle& T : Sheet.Triangles) Tris.push_back(T), Was.push_back(Told1), Material.push_back(&First.Material);
            for (const size_t I : Sheet.Of) Written.push_back({ Of[I][0], Of[I][1], Of[I][2] });
        }
    }
    for (size_t O = 0; O < Scene.Objects.size(); O++)
    {
        if (DrawnWorld::Owner(Scene.Objects[O].Name) != 0) continue;
        for (size_t Si = 0; Si < Scene.Objects[O].Surfaces.size(); Si++)
        {
            const Surface& S = Scene.Objects[O].Surfaces[Si];
            const bool Weights = Scene.LayerWeights(S.Material);
            for (size_t K = 0; K * 3 + 2 < S.Indices.size(); K++)
            {
                const WorldSurface* Of = Told(Scene, S, K);
                if (!Of || !Of->DecalLayer.empty() || Skip(O, Si, K)) continue;   // (a decal: above)
                Written.push_back({ O, Si, K });
                const PatchTriangle T = DrawnPatch(S, K, Weights, 0);
                const auto It = Left.find({ (uint32_t)O, (uint32_t)Si, (uint32_t)K });
                const auto Add = [&](const PatchTriangle& P) {
                    Tris.push_back(P);
                    Was.push_back(Of);
                    Material.push_back(&S.Material);
                };
                if (It == Left.end())
                {
                    Stats.OnPatches++;
                    Add(T);
                    continue;
                }
                bool Any = false;
                const V3 P3[3] = { T.V[0].P, T.V[1].P, T.V[2].P };
                for (const std::vector<V3>& W : It->second)
                {
                    if (W.size() < 3 || Thinness(W) < Speck) continue;
                    // each corner's UV, normal and colour from the triangle's
                    std::vector<PatchCorner> Corners;
                    for (const V3& P : W)
                    {
                        double U = 0, V = 0;
                        Over(P, P3, 1, U, V);
                        PatchCorner C = T.V[0];
                        C.P = P;
                        for (int A = 0; A < 2; A++) C.Uv[A] += (T.V[1].Uv[A] - T.V[0].Uv[A]) * U + (T.V[2].Uv[A] - T.V[0].Uv[A]) * V;
                        Corners.push_back(C);
                    }
                    const V3 N = Cross(Sub(P3[1], P3[0]), Sub(P3[2], P3[0]));
                    for (size_t J = 1; J + 1 < Corners.size(); J++)
                    {
                        PatchTriangle Piece;
                        Piece.V[0] = Corners[0], Piece.V[1] = Corners[J], Piece.V[2] = Corners[J + 1];
                        if (Dot(Cross(Sub(Piece.V[1].P, Piece.V[0].P), Sub(Piece.V[2].P, Piece.V[0].P)), N) < 0) std::swap(Piece.V[1], Piece.V[2]);
                        Add(Piece);
                        Any = true;
                    }
                }
                (Any ? Stats.Cut : Stats.OnBrushes)++;
                if (!Any) Drawn.Take(O, Si, K);
            }
        }
    }

    // ---- the collision triangles lying on them
    const Collision& Clip = Scene.Collision;
    const size_t Count = Triangles.size() / 3;
    std::vector<int64_t> Takes(Tris.size(), -1);   // the contents a patch's triangle collides with (-1 none)
    std::vector<char> Taken(Count, 0);
    if (Materials.size() == Count)
    {
        Near Grid(Inset);
        std::vector<V3> Normal(Tris.size());
        for (size_t I = 0; I < Tris.size(); I++)
        {
            const V3 P[3] = { Tris[I].V[0].P, Tris[I].V[1].P, Tris[I].V[2].P };
            Normal[I] = Cross(Sub(P[1], P[0]), Sub(P[2], P[0]));
            Normal[I] = Mul(Normal[I], 1.0 / (std::max)(Length(Normal[I]), 1e-12));
            Grid.Add((uint32_t)I, P);
        }
        std::vector<std::vector<uint32_t>> On(Count);   // the triangles each lies on
        std::vector<char> Ranks(Count, 0);              // found at
        const auto Fits = [&](uint32_t I, int Rank, const std::string& Name) {
            const bool Decal = Was[I]->Was == WorldSurface::Kind::Decal;
            if (Rank == 3) return Was[I]->Collides && !Decal && *Material[I] == Name;
            return (Was[I]->Collides ? (Decal ? 2 : 0) : Decal ? 3 : 1) == Rank;
        };
        struct None {};
        if (!ParallelFor<None>(Count, 256, [&](size_t T, None&) {
                V3 P[3];
                for (int J = 0; J < 3; J++)
                    for (int A = 0; A < 3; A++) P[J][A] = Clip.Vertices[(size_t)Triangles[T * 3 + J] * 3 + A];
                V3 N = Cross(Sub(P[1], P[0]), Sub(P[2], P[0]));
                const double L = Length(N);
                if (L < 1e-9 || Materials[T] >= Clip.Materials.size()) return;
                N = Mul(N, 1.0 / L);
                const std::string& Name = Clip.Materials[Materials[T]].first;
                // seven points inside it, each on (or, of the same material, a little over) a triangle;
                // the colliding surfaces first, then any other, a decal last
                // (what it covers between them is given its contents below)
                static const double Points[7][3] = { { 1, 1, 1 }, { 8, 1, 1 }, { 1, 8, 1 }, { 1, 1, 8 }, { 4, 4, 1 }, { 1, 4, 4 }, { 4, 1, 4 } };
                for (const int Rank : { 0, 1, 2, 3 })
                {
                    std::vector<uint32_t> Mine;
                    size_t Held = 0;
                    for (const auto& W : Points)
                    {
                        const double Sum = W[0] + W[1] + W[2];
                        const V3 Q = Add(Add(Mul(P[0], W[0] / Sum), Mul(P[1], W[1] / Sum)), Mul(P[2], W[2] / Sum));
                        bool Found = false;
                        Grid.Each(Q, [&](uint32_t I) {
                            if (!Fits(I, Rank, Name)) return;
                            const double Far = Rank == 3 ? Inset : Sheet, Same = Rank == 3 ? 0.7 : 0.99;
                            if (Dot(Normal[I], N) < Same) return;
                            const V3 T3[3] = { Tris[I].V[0].P, Tris[I].V[1].P, Tris[I].V[2].P };
                            double U, V;
                            if (std::fabs(Dot(Normal[I], Sub(Q, T3[0]))) > Far || !Over(Q, T3, Rank == 3 ? 1.0 : Sheet, U, V)) return;
                            Found = true;
                            Mine.push_back(I);
                        });
                        Held += Found;
                    }
                    if (Held < 7) continue;
                    std::sort(Mine.begin(), Mine.end());
                    Mine.erase(std::unique(Mine.begin(), Mine.end()), Mine.end());
                    On[T] = std::move(Mine), Ranks[T] = (char)Rank;
                    return;
                }
            }))
            return false;
        // the contents of the first (largest contents wins a tie of two: never less solid)
        for (size_t T = 0; T < Count; T++)
        {
            if (On[T].empty()) continue;
            const uint32_t C = Clip.Materials[Materials[T]].second & ~NotKept;
            // only what a drawn patch can say
            if (!WorldRebuild::Drawn(C)) continue;
            for (const uint32_t I : On[T])
                if (Takes[I] < 0 || (C & Solid)) Takes[I] = C;
            Taken[T] = 1;
        }
        // the pieces those triangles cover too, between the seven points: without them the collision has holes
        Near Held(Inset);
        std::vector<V3> Facing(Count);
        const auto CornersOf = [&](size_t T, V3 (&P)[3]) {
            for (int J = 0; J < 3; J++)
                for (int A = 0; A < 3; A++) P[J][A] = Clip.Vertices[(size_t)Triangles[T * 3 + J] * 3 + A];
        };
        for (size_t T = 0; T < Count; T++)
        {
            if (!Taken[T]) continue;
            V3 P[3];
            CornersOf(T, P);
            Facing[T] = Cross(Sub(P[1], P[0]), Sub(P[2], P[0]));
            Facing[T] = Mul(Facing[T], 1.0 / (std::max)(Length(Facing[T]), 1e-12));
            Held.Add((uint32_t)T, P);
        }
        std::vector<char> Between(Tris.size(), 0);
        if (!ParallelFor<None>(Tris.size(), 256, [&](size_t I, None&) {
                if (Takes[I] >= 0) return;
                static const double Inner[7][3] = { { 1, 1, 1 }, { 18, 1, 1 }, { 1, 18, 1 }, { 1, 1, 18 }, { 9, 9, 1 }, { 1, 9, 9 }, { 9, 1, 9 } };
                for (const auto& W : Inner)
                {
                    const double Sum = W[0] + W[1] + W[2];
                    const V3 Q = Add(Add(Mul(Tris[I].V[0].P, W[0] / Sum), Mul(Tris[I].V[1].P, W[1] / Sum)), Mul(Tris[I].V[2].P, W[2] / Sum));
                    Held.Each(Q, [&](uint32_t T) {
                        const int Rank = Ranks[T];
                        const uint32_t C = Clip.Materials[Materials[T]].second & ~NotKept;
                        if ((Takes[I] >= 0 && !(C & Solid)) || !Fits((uint32_t)I, Rank, Clip.Materials[Materials[T]].first) || Dot(Normal[I], Facing[T]) < (Rank == 3 ? 0.7 : 0.99)) return;
                        V3 P[3];
                        CornersOf(T, P);
                        double U, V;
                        if (std::fabs(Dot(Facing[T], Sub(Q, P[0]))) > (Rank == 3 ? Inset : Sheet) || !Over(Q, P, 0, U, V)) return;
                        Takes[I] = C, Between[I] = 1;
                    });
                }
            }))
            return false;
        Stats.CollidesBetween = (size_t)std::count(Between.begin(), Between.end(), 1);
    }
    std::vector<uint32_t> KeptTriangles, KeptMaterials;
    for (size_t T = 0; T < Count; T++)
    {
        if (Taken[T])
        {
            Stats.CollisionOnPatches++;
            continue;
        }
        Stats.CollisionLeft++;
        KeptTriangles.insert(KeptTriangles.end(), Triangles.begin() + (ptrdiff_t)(T * 3), Triangles.begin() + (ptrdiff_t)(T * 3 + 3));
        if (Materials.size() == Count) KeptMaterials.push_back(Materials[T]);
    }

    // ---- joined
    std::map<PatchLook, uint32_t> Numbers;
    for (size_t I = 0; I < Tris.size(); I++)
    {
        PatchLook L;
        L.Material = *Material[I];
        L.DecalLayer = Was[I]->DecalLayer;
        // One whose surface says it collides, on no collision triangle: the game stops nothing there but by
        // its brushes and the collision triangles left, all written on their own.
        L.Contents = Takes[I] >= 0 ? ContentsLine((uint32_t)Takes[I]) : "nonColliding";
        Stats.CollidesNot += Takes[I] < 0 && Was[I]->Collides;
        const auto [It, New] = Numbers.emplace(L, (uint32_t)Looks.size());
        if (New) Looks.push_back(L);
        Tris[I].Group = It->second;
    }
    // ---- the source's own patches where the clip map's order tells them, the others joined
    std::vector<PatchGrid> InOrder;
    if (!Clip.Triangles.empty())
    {
        std::map<std::string, uint32_t> Names;
        std::vector<uint32_t> MaterialOf;
        for (const PatchLook& L : Looks) MaterialOf.push_back(Names.emplace(L.Material + "\n" + L.DecalLayer, (uint32_t)Names.size()).first->second);
        std::vector<uint32_t> Stored = Clip.Triangles;   // (the reader turned them round)
        for (size_t T = 0; T * 3 < Stored.size(); T++) std::swap(Stored[T * 3 + 1], Stored[T * 3 + 2]);
        std::vector<char> ByThem;
        InOrder = GridsInOrder(Clip.Vertices, Stored, Tris, MaterialOf, ByThem, Stats.Order);
        size_t Kept = 0;
        for (size_t I = 0; I < Tris.size(); I++)
            if (!ByThem[I]) Tris[Kept++] = Tris[I];
        Tris.resize(Kept);
    }
    if (!JoinPatches(Tris, Out, Stats.Join, Tick)) return false;
    Out.insert(Out.end(), InOrder.begin(), InOrder.end());
    Stats.Bridges = BridgePatches(Out, Room);
    std::vector<char> Curved(Out.size(), 0);
    struct None {};
    ParallelFor<None>(Out.size(), 64, [&](size_t I, None&) {
        PatchGrid& G = Out[I];
        if (!G.Told || (G.Width == 2 && G.Height == 2)) TurnAsSource(G);
        Curved[I] = Looks[G.Group].DecalLayer.empty() && FindCurve(G);
    });
    Stats.Curves = (size_t)std::count(Curved.begin(), Curved.end(), 1);
    if (Out.size() > Most) return true;
    Triangles = std::move(KeptTriangles), Materials = std::move(KeptMaterials);
    for (const auto& [O, S, K] : Written) Drawn.Take(O, S, K);
    return true;
}
}
