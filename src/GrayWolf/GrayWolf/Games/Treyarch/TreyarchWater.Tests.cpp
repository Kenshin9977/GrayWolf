#include "stdafx.h"

// TreyarchMaterials::DescribeWater's checks (run by `self-test`): Black Ops 4's river (mp_jungle2, technique
// set ec5fa6fdd1abe19) and a water with a picture for its colour, then through the sidecar and back.

#include "GameReaders.h"
#include "Games/Treyarch/TreyarchMaps.h"
#include "Games/Treyarch/TreyarchMaterials.h"
#include "MapDecals.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>

int TreyarchMaterials::WaterSelfTest(std::string& Failures)
{
    int Failed = 0;
    const auto Check = [&](bool Ok, const char* What) { if (!Ok) Failed++, Failures += std::format("TreyarchWater: {}\n", What); };
    const auto Near = [](float A, float B) { return std::abs(A - B) < 1e-4f; };

    std::vector<uint8_t> Blob(0x100, 0);
    const auto Put = [&Blob](size_t At, std::initializer_list<float> Values) { for (float V : Values) std::memcpy(Blob.data() + At, &V, 4), At += 4; };
    Put(0x24, { 1 }), Put(0x28, { 24, 24 }), Put(0x30, { 0, 1 }), Put(0x60, { -1, 3.906e-07f, -1, 6.25e-06f }), Put(0x70, { 0.99f, 0.01f });
    Put(0x80, { 0.2f, -0.1f, 1 }), Put(0x90, { 0.5f, 0.25f, 0.125f, 0.75f }), Put(0xa0, { 0.7f, 0.8f }), Put(0xb0, { 300, 1 });
    Materials::Recipe R = { { "recipe", "water" }, { "water_flow_on", "0x24" }, { "water_tile", "0x28" }, { "water_flow", "0x30" }, { "water_lobe", "0x60" },
        { "water_lobe_weight", "0x70" }, { "water_slope", "0x80" }, { "water_opacity", "0xa4" }, { "water_reach", "0xb0" }, { "water_color", "A0AB1041" } };
    Materials::Source M;
    M.Name = "river";
    for (const auto& [Semantic, Path] : { std::pair<uint32_t, const char*>{ ColorMap, "strip" }, { NormalMap, "waves" }, { 0x06592A6E, "flow" }, { 0x4E82BD61, "ramp" }, { 0xD8BD9CD3, "mud" } })
    {
        Materials::Source::Image I;
        I.Semantic = Semantic, I.Path = Path;
        M.Images.push_back(I);
    }

    Materials::Description D;
    D.Name = "river", D.Albedo.Path = "strip", D.Normal.Path = "waves";
    Check(DescribeWater(R, Blob, M, D), "the river is a water");
    const Materials::WaterSurface& W = D.Water;
    Check(W.On && W.View.Path == "strip" && W.Ramp.Path == "ramp" && D.Albedo.Empty(), "its colour is the strip, not a picture on it");
    Check(Near(W.Opacity, 0.8f) && Near(W.DepthFade, 1.0f / 300) && Near(W.UVScale[0], 24), "its opacity from above, its reach, its tiling");
    Check(D.Normal.Path == "waves" && Near(D.Slope.Scale[0], 0.2f) && Near(D.Slope.Bias[1], -0.1f), "its slopes");
    Check(W.Flow.Path == "flow" && Near(W.FlowScale[0], 0) && Near(W.FlowScale[1], 1), "its waves by the flow");
    Check(Near(D.RoughnessValue, 0.025f), "the heavier lobe's roughness");

    // a reach of 10000 inches through the sidecar (its inverse rounded to thousandths was 0)
    {
        Materials::Sidecar Out, In;
        Out.Game = "bo4", Out.Materials = { D }, Out.Sources = { M };
        Out.Materials[0].Water.DepthFade = 1.0f / 10000, Out.Materials[0].OpacityValue = 0.5f;
        std::error_code Ec;
        const std::filesystem::path File = std::filesystem::temp_directory_path(Ec) / std::format("graywolf_water_{}.materials.json", GetCurrentProcessId());
        const bool Through = Materials::WriteSidecar(File.string(), Out) && Materials::ReadSidecar(File.string(), In) && In.Materials.size() == 1;
        std::filesystem::remove(File, Ec);
        Check(Through && std::abs(In.Materials[0].Water.DepthFade - 1e-4f) < 1e-7f, "a deep reach through the sidecar");
        Check(Through && In.Materials[0].Water.Ramp.Path == "ramp" && In.Materials[0].Water.View.Path == "strip" && Near(In.Materials[0].Water.FlowScale[1], 1), "its strips and flow through the sidecar");
        Check(Through && Near(In.Materials[0].OpacityValue, 0.5f), "a film's opacity through the sidecar");
    }

    // mp_ethiopia's mtl_p7_eth_vista_water: a sea, deep and shallow by its control map, its bed where the map says
    {
        std::vector<uint8_t> Sea(672, 0);
        const auto Set = [&](size_t At, std::initializer_list<float> V) { std::memcpy(Sea.data() + At, V.begin(), V.size() * 4); };
        Set(184, { 100, 100 }), Set(272, { 20000, 2e6f, 0.01698f, 0.983f }), Set(324, { 0.1f }), Set(340, { 0.8f, -0.4f });
        Set(384, { 0.1319f, 0.1812f, 0.08516f }), Set(400, { 0.01356f, 0.0331f, 0.02196f }), Set(420, { 0.07227f });
        const Materials::Recipe Row = { { "water_color", "A0AB1041" }, { "water_control", "67098A9B" }, { "water_shallow", "0x180" }, { "water_deep", "0x190" },
                                        { "water_shallow_scatter", "0x1a0" }, { "water_deep_scatter", "0x1b0" }, { "water_bed", "0x130" }, { "water_f0", "0x118" },
                                        { "water_mirror", "0x144" }, { "water_power", "0x110" }, { "water_slope", "0x154" }, { "water_tile", "0xb8" } };
        Materials::Source M;
        M.Images = { { .Path = "sand", .Semantic = 0xA0AB1041 }, { .Path = "control", .Semantic = 0x67098A9B } };
        Materials::Sidecar Out, In;
        const bool Sees = TreyarchMaterials::DescribeWater(Row, ByteView(Sea.data(), Sea.size()), M, Out.Materials.emplace_back());
        const Materials::WaterSurface& S = Out.Materials[0].Water;
        Check(Sees && S.Control.Path == "control" && Out.Materials[0].Albedo.Path == "sand" && S.Ramp.Empty(), "a sea's maps");
        Check(Near(S.Body[0][1], 0.1812f) && Near(S.Body[1][0], 0.01356f) && Near(S.Scatter[0][1], 0.07227f) && Near(S.Mirror, 0.1f) && Near(S.F0, 0.01698f), "a sea's colours");
        Check(Near(Out.Materials[0].RoughnessValue, 0.1f) && S.BedScale[0] == 0.0f && Out.Materials[0].Alpha == Materials::AlphaMode::Opaque, "a sea's surface");
    }

    // the world surfaces left out: those of a material never drawn, read once each
    {
        std::vector<uint8_t> Zone(4 * Treyarch::SurfaceSize, 0);
        for (int S = 0; S < 4; S++) Zone[(size_t)((S * Treyarch::SurfaceSize) + Treyarch::SurfaceMaterial)] = S == 1 || S == 3 ? 7 : 9;
        const ByteView View(Zone);
        Maps::WorldLayout L;
        L.Image = &View, L.Surfaces = 0, L.SurfaceCount = 4, L.SurfaceSize = Treyarch::SurfaceSize, L.Material = Treyarch::SurfaceMaterial;
        int Reads = 0;
        const auto Out = Treyarch::UndrawnSurfaces(L, [&](uint64_t Address) { Reads++; return Address != 7; });
        Check(Out == std::unordered_set<uint32_t>{ 1, 3 } && Reads == 2, "the surfaces never drawn");
        Maps::MapScene Scene;
        for (const char* Name : { "glass", "invisible" }) Scene.Materials[Name].Name = Name;
        Maps::Surface Kept, Gone;
        Kept.Material = "glass", Kept.Indices = { 0, 1, 2 }, Gone.Material = "invisible", Gone.Indices = { 0, 1, 2, 2, 1, 0 };
        Scene.Models["window"].Surfaces = { Kept, Gone }, Scene.Models["logo"].Surfaces = { Gone };
        Check(Maps::DropMaterials(Scene, { "invisible" }) == 4 && Scene.Models.size() == 1 && Scene.Models["window"].Surfaces.size() == 1 &&
                  Scene.Materials.size() == 1, "a material another zone says is never drawn");
        // mp_ethiopia's light_172: a spot without Radiant's falloff (its distance is twice its radius), cut_on 46
        std::vector<uint8_t> Lamp(564, 0);
        const auto Set = [&](size_t At, float V) { std::memcpy(Lamp.data() + At, &V, 4); };
        Lamp[64] = 2;
        Set(84, 828.0f), Set(88, 31043.5f), Set(104, 46.0f), Set(108, 414.0f), Set(112, 0.1f), Set(116, 0.85f);
        Set(164, 1.0f), Set(268, 0.906308f), Set(280, 0.1f), Set(284, 1.0f), Set(288, 0.1f), Set(292, 1.0f);
        Maps::MapScene Lit;
        Treyarch::Lights(ByteView(Lamp.data(), Lamp.size()), 0, 1,
                         { .Size = 564, .Color = 88, .Dir = 156, .CosHalfFov = 268, .Radius = 108, .GivenAt = 84, .Falloff = 104, .Superellipse = 280 }, Lit);
        const Maps::Light& Li = Lit.Lights.at(0);
        Check(Li.HasFalloff && Li.Attenuation == 828.0f * 828.0f && Li.Falloff[0] == 46.0f && Li.Falloff[1] == 414.0f &&
                  std::fabs(Li.Falloff[2] - 82.8f) < 0.01f && std::fabs(Li.Falloff[3] - 358.8f) < 0.01f, "a lamp's fades");
        Check(Li.InnerFromShape && std::fabs(Li.InnerHalfAngle() - 0.0466f) < 0.001f && std::fabs(Li.OuterHalfAngle() - 0.4363f) < 0.001f, "a spot's inner edge");
        Maps::MapScene Boxes;
        for (const char* Name : { "world", "brushmodel_1", "brushmodel_2" }) Boxes.Objects.emplace_back().Name = Name;
        Boxes.MapEnts = R"({ "classname" "volume_weathergrime" "model" "*1" }
{ "classname" "glass" "model" "*2" })";
        Check(Treyarch::PlaceBrushModels(Boxes) == 0 && Boxes.Objects.size() == 2 && Boxes.Objects[1].Name == "brushmodel_2", "a grime volume's box");
        Check(GameReaders::NoDrawGameFlags(0x45) && !GameReaders::NoDrawGameFlags(0x44), "the nodraw flag");
    }

    R["water_color"] = "D8BD9CD3", R["water_tint"] = "0x90";
    Check(DescribeWater(R, Blob, M, D) && D.Albedo.Path == "mud" && W.View.Empty() && Near(W.Tint[3], 0.75f), "a picture times its tint");
    Put(0xb0, { 0 });
    const Materials::Description Before = D;
    Check(!DescribeWater(R, Blob, M, D) && D.Albedo.Path == Before.Albedo.Path, "without a reach it is left alone");

    Materials::Description Cut;
    DescribeState({ { "blend", "cutout" }, { "vertex_alpha", "1" } }, Cut);
    Check(Cut.Alpha == Materials::AlphaMode::Cutout && Near(Cut.AlphaCutoff, 0.5f) && Cut.VertexAlpha, "an alpha tested set's cut-out");
    DescribeState({ { "blend", "cutout" }, { "cut_map", "6D0A6C98" }, { "cut_channel", "g" } }, Cut = {}, &(M.Images[0].Semantic = 0x6D0A6C98, M));
    Check(Cut.AlphaMap.Image.Path == "strip" && Cut.AlphaMap.Image.Channel == 1, "one cut by a map of its own");

    // mp_jungle2's 3a9c957f0f11d0a: a thick pane; a leaf (its thickness, its scatter colour, the albedo's root)
    {
        std::vector<uint8_t> Pane(0x100, 0);
        const auto Set = [&](size_t At, std::initializer_list<float> V) { std::memcpy(Pane.data() + At, V.begin(), V.size() * 4); };
        Set(0x4, { 0.11444f, 0.0f, 0.0f }), Set(0x10, { 0.0116f, 0.60383f, 0.39572f, 10, 0, 1, 1, 1 }), Set(0x3c, { 0.7f });
        Materials::Source G;
        G.Images = { { .Path = "thick", .Semantic = 0x2335512A } };
        Materials::Description Glass, Leaf;
        const ByteView Constants(Pane.data(), Pane.size());
        Check(DescribeGlass({ { "glass", "1" }, { "glass_tint", "0x3c" }, { "glass_body", "0x4" }, { "glass_absorb", "0x10" }, { "glass_thickness", "0x1c" }, { "glass_absorption", "0x24" },
                              { "glass_transmit", "0x28" }, { "glass_map", "2335512A" } }, Constants, G, Glass) &&
                  Near(Glass.Glass.Opacity, 0.724f) && std::fabs(Glass.Glass.Absorb[1] - 12.0766f) < 0.001f && Glass.Glass.Thickness.Path == "thick" && Glass.Alpha == Materials::AlphaMode::Blend,
              "a thick pane");
        DescribeThrough({ { "scatter_color", "0x10" }, { "scatter_map", "2335512A" }, { "scatter_channel", "r" }, { "scatter_power", "0.5" } }, Constants, G, Leaf);
        Check(Leaf.Transmission.Image.Invert && Near(Leaf.Transmission.Power, 0.5f) && Near(Leaf.Transmission.Color[2], 0.39572f), "a leaf's light through");
    }

    // a decal's box over the middle of a floor of 100 units a side: cut to it, on its own UVs, its paint in the alpha
    {
        Maps::MapScene Room;
        Maps::Surface Floor;
        Floor.Material = "floor", Floor.Indices = { 0, 1, 2, 0, 2, 3 };
        for (const auto& [X, Y] : { std::pair<float, float>{ 0, 0 }, { 100, 0 }, { 100, 100 }, { 0, 100 } }) Floor.Vertices.push_back({ { X, Y, 0 }, { 0, 0, 1 }, { 0, 0 } });
        Room.Objects.emplace_back().Surfaces = { Floor, Floor };   // (two layers in one place: one decal)
        Maps::DecalBox Box;
        Box.Material = "stain";
        const float Up[9] = { 0, 0, 1, 1, 0, 0, 0, 1, 0 }, Middle[3] = { 50, 50, 0 }, Half[3] = { 4, 10, 20 };
        std::copy_n(Up, 9, Box.Axis), std::copy_n(Middle, 3, Box.Origin), std::copy_n(Half, 3, Box.Half);
        Box.Paint = { 0, 255, 0, 255 }, Box.PaintWidth = Box.PaintHeight = 2;
        Room.Decals = { Box };
        Box.Axis[2] = -1;   // the same facing down: nothing of the floor
        Room.Decals.push_back(Box);
        Check(Maps::ProjectDecals(Room, [](const std::string& N) { return N == "floor"; }) == 1 && Room.Objects.size() == 2, "a decal on a floor, none under it");
        float Area = 0, Low = 1, High = 0;
        bool Alphas = true;
        const Maps::Surface& Made = Room.Objects.back().Surfaces.at(0);
        for (size_t I = 0; I + 2 < Made.Indices.size(); I += 3)
        {
            const auto &A = Made.Vertices[Made.Indices[I]], &B = Made.Vertices[Made.Indices[I + 1]], &C = Made.Vertices[Made.Indices[I + 2]];
            Area += std::fabs(((B.Pos[0] - A.Pos[0]) * (C.Pos[1] - A.Pos[1])) - ((B.Pos[1] - A.Pos[1]) * (C.Pos[0] - A.Pos[0]))) / 2;
        }
        for (const auto& V : Made.Vertices)
        {
            Low = std::min(Low, V.Uv[0]), High = std::max(High, V.Uv[0]);
            Alphas = Alphas && (V.Uv[0] > 0.01f || V.Color[3] == 0) && (V.Uv[0] < 0.99f || V.Color[3] == 255);
        }
        Check(Area > 390 && Area < 801 && Near(High, 1) && Low >= 0 && Alphas, "its part of the floor, its UVs, its paint");
    }

    // the games' own seas through their adapters, with the tables beside the exe (their rows have no water_reach)
    for (const auto& [Engine, Table, Row, Techset] : { std::array<const char*, 4>{ "T8", "bo4", "0xcce41508d3dd17f", "cce41508d3dd17f" }, { "T8", "bo4", "0xe085cd6f9ed0f72", "e085cd6f9ed0f72" },
                                                       { "T9", "t9", "0xa728ae1e16809fe", "xtechset_a728ae1e16809fe" } })
    {
        if (Materials::ShadingRecipe(Table, Row) == nullptr) continue;   // no tables here
        const std::vector<uint8_t> Zero(0x1000, 0);
        Materials::Source M;
        M.Name = "sea", M.Techset = Techset, M.Constants = { Zero };
        M.Images = { { .Path = "bed", .Semantic = 0xA0AB1041 }, { .Path = "control", .Semantic = 0x67098A9B }, { .Path = "waves", .Semantic = NormalMap } };
        Check(Materials::AdapterFor(Engine).Describe(M).Water.On, "a game's sea is a water");
    }
    return Failed;
}
