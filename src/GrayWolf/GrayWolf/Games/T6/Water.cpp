#include "stdafx.h"

#include "Games/T6/Water.h"

#include "MapScene.h"
#include "MapSky.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// The shore sea's pixel shader, term by term: graywolf-tools docs/games/T6.md, "Water".
namespace T6Water
{
namespace
{
    uint32_t HashOf(const char* Name)
    {
        uint32_t H = 0;
        for (; *Name; Name++) H = (H * 33) ^ (uint32_t)((uint8_t)*Name | 0x20);
        return H;
    }

    // World x and y of a material's UVs, (U, V, 1) times a row each, by least squares over its vertices
    struct Placement
    {
        double Row[2][3] = {};
        bool Fits = false;
        void World(double U, double V, double Out[2]) const
        {
            for (int A = 0; A < 2; A++) Out[A] = Row[A][0] * U + Row[A][1] * V + Row[A][2];
        }
    };

    Placement PlacementOf(const Maps::MapScene& Scene, const std::string& Material)
    {
        constexpr double Most = 16;   // inches off, a choice: a texel and a half of mp_castaway's 1024 map
        const auto Each = [&](const auto& Do) {
            for (const Maps::Mesh& M : Scene.Objects)
                for (const Maps::Surface& S : M.Surfaces)
                    if (S.Material == Material)
                        for (const Maps::Vertex& V : S.Vertices) Do(V);
        };
        Placement P;
        size_t N = 0;
        double Uv[2] = {}, Xy[2] = {};
        Each([&](const Maps::Vertex& V) {
            N++;
            for (int A = 0; A < 2; A++) Uv[A] += V.Uv[A], Xy[A] += V.Pos[A];
        });
        if (N < 3) return P;
        for (int A = 0; A < 2; A++) Uv[A] /= (double)N, Xy[A] /= (double)N;
        double Uu = 0, Vv = 0, Cross = 0, To[2][2] = {};
        Each([&](const Maps::Vertex& V) {
            const double U = V.Uv[0] - Uv[0], W = V.Uv[1] - Uv[1];
            Uu += U * U, Vv += W * W, Cross += U * W;
            for (int A = 0; A < 2; A++) To[A][0] += U * (V.Pos[A] - Xy[A]), To[A][1] += W * (V.Pos[A] - Xy[A]);
        });
        const double Det = Uu * Vv - Cross * Cross;
        if (!(Det > 1e-12)) return P;
        for (int A = 0; A < 2; A++)
        {
            P.Row[A][0] = (To[A][0] * Vv - To[A][1] * Cross) / Det;
            P.Row[A][1] = (To[A][1] * Uu - To[A][0] * Cross) / Det;
            P.Row[A][2] = Xy[A] - P.Row[A][0] * Uv[0] - P.Row[A][1] * Uv[1];
        }
        P.Fits = true;
        Each([&](const Maps::Vertex& V) {
            double At[2];
            P.World(V.Uv[0], V.Uv[1], At);
            for (int A = 0; A < 2; A++) P.Fits &= std::fabs(At[A] - V.Pos[A]) <= Most;
        });
        return P;
    }

    // An image's channel in the mean, 1 without it
    float Mean(const Texels& Map, int Channel)
    {
        if (Map.Empty()) return 1;
        double Sum = 0;
        for (size_t K = Channel; K < Map.Rgba.size(); K += 4) Sum += Map.Rgba[K];
        return (float)(Sum / (double)(Map.Rgba.size() / 4));
    }

    // The depth (g) a control map has in the mean; the deep water's without it, a choice
    float MeanDepth(const Texels& Control) { return Mean(Control, 1); }

    uint8_t Byte(float V) { return (uint8_t)std::lround(std::clamp(V, 0.0f, 1.0f) * 255); }
}

bool Constant(const Blocks& Constants, const char* Name, float Out[4])
{
    const uint32_t Want = HashOf(Name);
    for (size_t At = 0; !Constants.empty() && At + 0x20 <= Constants[0].size(); At += 0x20)
    {
        uint32_t Hash;
        std::memcpy(&Hash, Constants[0].data() + At, 4);
        if (Hash != Want) continue;
        std::memcpy(Out, Constants[0].data() + At + 0x10, 16);
        return true;
    }
    return false;
}

void SetConstant(Blocks& Constants, const char* Name, const float Value[3])
{
    uint8_t Def[0x20] = {};
    const uint32_t Hash = HashOf(Name);
    std::memcpy(Def, &Hash, 4);
    std::memcpy(Def + 4, Name, (std::min)(std::strlen(Name), (size_t)12));
    std::memcpy(Def + 0x10, Value, 12);
    if (Constants.empty()) Constants.emplace_back();
    Constants[0].insert(Constants[0].end(), Def, Def + sizeof(Def));
}

void FlowColor(Blocks& Constants, const Texels& Control)
{
    float Shallow[4], Deep[4], Scatter[4], DeepScatter[4];
    if (!Constant(Constants, "waterColorShallow", Shallow) || !Constant(Constants, "waterColorDeepDelta", Deep) ||
        !Constant(Constants, "waterColorShallowScatter", Scatter) || !Constant(Constants, "waterColorDeepScatterDelta", DeepScatter))
        return;
    const float T = MeanDepth(Control);
    const auto Seen = [&](const char* Name, float F) {
        float Out[3];
        for (int K = 0; K < 3; K++)
        {
            const float Under = Scatter[K] + T * DeepScatter[K];
            Out[K] = (std::max)(0.0f, Under + (Shallow[K] + T * Deep[K] - Under) * F);
        }
        SetConstant(Constants, Name, Out);
    };
    Seen("graywolfColor", Shallow[3] + Deep[3]);
    Seen("graywolfFacing", Shallow[3]);
}

void DebrisTile(const Maps::MapScene& Scene, Maps::Material& Material)
{
    float Scale[4] = {};
    if (!Constant(Material.Constants, "debrisFlowWorldUVScale", Scale)) return;
    const Placement P = PlacementOf(Scene, Material.Name);
    float Tile[3] = { 1, 1, 1 };
    for (int A = 0; A < 2; A++)
        if (const double Long = std::hypot(P.Row[0][A], P.Row[1][A]); Long > 0) Tile[A] = (float)(Long * Scale[A]);
    SetConstant(Material.Constants, "graywolfTile", Tile);
}

void ShoreColor(Maps::MapScene& Scene, Maps::Material& Material, const Texels& Control, const Texels& Foam, const float Sun[3], float Up)
{
    float Shallow[4], Deep[4], Scatter[4], DeepScatter[4], Ambient[4] = {}, FoamUv[4] = {}, Fresnel[4] = { 0, 0, 0.0204f, 0.9796f };
    if (!Constant(Material.Constants, "waterColorShallow", Shallow) || !Constant(Material.Constants, "waterColorDeepDelta", Deep) ||
        !Constant(Material.Constants, "waterColorShallowScatter", Scatter) || !Constant(Material.Constants, "waterColorDeepScatterDelta", DeepScatter))
        return;
    Constant(Material.Constants, "customLightmapShadowColor", Ambient);
    Constant(Material.Constants, "controlVar0", Fresnel);
    const bool Foams = Constant(Material.Constants, "shoreUVcontrol", FoamUv);

    // T: the depth (the control map's g), Facing: n.v
    const auto Light = [&](float Facing, int K) { return Sun[K] * (Up > 0 ? Up / (Up + Facing) : 0.0f) + Ambient[K]; };
    const auto Colour = [&](float T, int K) { return (std::max)(0.0f, Shallow[K] + T * Deep[K]); };
    const auto Scattered = [&](float T, int K) { return (std::max)(0.0f, Scatter[K] + T * DeepScatter[K]); };
    const auto Water = [&](float T, float Facing, int K) {
        const float F = Fresnel[2] + Fresnel[3] * std::pow(1 - Facing, 5.0f);
        return (Scattered(T, K) + (Colour(T, K) - Scattered(T, K)) * F) * Light(Facing, K);
    };

    const Placement P = Control.Empty() || Foam.Empty() || !Foams ? Placement() : PlacementOf(Scene, Material.Name);
    if (!P.Fits)
    {
        // One depth for the whole sheet: its map's mean, what the smallest mips give the far sheet
        // (its UVs reach 7 500 repeats on mp_castaway); without the map the deep water's, a choice.
        // Seen at a grazing angle the body is weighed by 1 - F = 0: there the scatter, F's small part left out.
        // Over the foam by the map's a, its reflection too, as the near sheet's texels below: 0.416 on
        // mp_hijacked's far sheet as at the near one's edge (taken for 1 it was a pale band past a dark sea)
        const float T = MeanDepth(Control), Shown = Foam.Empty() || !Foams ? 1.0f : Mean(Control, 3);
        float Grazing[3], Facing[3];
        for (int K = 0; K < 3; K++)
        {
            const float Texel = Foam.Empty() ? 0.0f : Mean(Foam, K);
            float Bubbles = Texel * Texel * Light(1, K);
            Bubbles += (Bubbles * Colour(T, K) - Bubbles) * Shown;
            Grazing[K] = Bubbles + (Scattered(T, K) * Light(0, K) - Bubbles) * Shown;
            Facing[K] = Bubbles + (Water(T, 1, K) - Bubbles) * Shown;
        }
        const float Whole[3] = { Shown, Shown, Shown };
        SetConstant(Material.Constants, "graywolfShown", Whole);
        SetConstant(Material.Constants, "graywolfColor", Grazing);
        SetConstant(Material.Constants, "graywolfFacing", Facing);
        return;
    }

    // What is under the reflection at each texel of the control map, as two colour maps of gamma 2 (cut
    // over 1), at a grazing view and straight down, as the far sheet's two colours (one at n.v 0.5 left a seam
    // between the two sheets): the water, over the foam by the map's a. The reflection takes 1 - F of it,
    // F's small part of the grazing scatter left out as there
    std::vector<uint8_t> Rgb(Control.Rgba.size() / 4 * 3), Down(Rgb.size()), Over(Rgb.size());
    // (their texels are over the brightest the depths give: the grazing scatter passes 1)
    float Brightest = 1;
    for (int K = 0; K < 3; K++)
        for (const float T : { 0.0f, 1.0f }) Brightest = (std::max)({ Brightest, Scattered(T, K) * Light(0, K), Water(T, 1, K) });
    const auto Wrap = [](double X, uint32_t N) { return (std::min)((uint32_t)((X - std::floor(X)) * N), N - 1); };
    for (uint32_t Y = 0; Y < Control.H; Y++)
        for (uint32_t X = 0; X < Control.W; X++)
        {
            const size_t At = (size_t)Y * Control.W + X;
            const float T = Control.Rgba[At * 4 + 1], Shown = Control.Rgba[At * 4 + 3];
            double World[2];
            P.World((X + 0.5) / Control.W, (Y + 0.5) / Control.H, World);
            const size_t Column = Wrap(World[0] * FoamUv[0], Foam.W), Row = Wrap(World[1] * FoamUv[1], Foam.H);
            const float* Texel = &Foam.Rgba[(Row * Foam.W + Column) * 4];
            for (int K = 0; K < 3; K++)
            {
                for (int Facing = 0; Facing < 2; Facing++)
                {
                    float Bubbles = Texel[K] * Texel[K] * Light(1, K);   // (lit from above, whatever the view)
                    Bubbles += (Bubbles * Colour(T, K) - Bubbles) * Shown;
                    const float Under = Facing ? Water(T, 1, K) : Scattered(T, K) * Light(0, K);
                    (Facing ? Down : Rgb)[At * 3 + K] = Byte(std::sqrt((std::max)(0.0f, Bubbles + (Under - Bubbles) * Shown) / Brightest));
                }
                Over[At * 3 + K] = Byte(Shown);
            }
        }
    const std::string BodyName = Material.Name + "_water", CoverName = Material.Name + "_water_cover", DownName = Material.Name + "_water_facing";
    Maps::RgbPng(Rgb, Control.W, Control.H, Scene.Images[BodyName].Png);
    Maps::RgbPng(Down, Control.W, Control.H, Scene.Images[DownName].Png);
    Material.Textures.push_back({ BodyFacing, DownName });
    const float Scale[3] = { Brightest, Brightest, Brightest };
    SetConstant(Material.Constants, "graywolfBody", Scale);
    Maps::RgbPng(Over, Control.W, Control.H, Scene.Images[CoverName].Png);
    Material.Textures.push_back({ Body, BodyName });
    Material.Textures.push_back({ Cover, CoverName });
    Material.ColorMap = BodyName;   // the .glb's, which named a normal map
}
}
