#include "stdafx.h"

// The alpha modes' checks (run by `self-test`): what a character's skin, eyes, lashes and hair are taken for. An eye or a
// skin taken for a cutout is drawn with holes (Black Ops III, Black Ops 6, Modern Warfare 4; reported 2027-01-02).

#include "MaterialDescription.h"

#include <format>

int Materials::AlphaSelfTest(std::string& Failures)
{
    int Failed = 0;
    const auto Check = [&](bool Good, const char* What) {
        if (!Good) Failed++, Failures += std::format("Material alpha: {}\n", What);
    };
    Check(!LooksAlphaTested("c_gen_eye_brown") && !LooksAlphaTested("furniture_mattresses_01_white"), "\"brown\" and \"furniture\" are no brow and no fur");
    Check(LooksAlphaTested("c_gen_eyebrow_brown") && LooksAlphaTested("wolf_fur"), "a brow and a fur are cutouts");

    const auto Of = [](const char* Engine, const char* Name, const char* Techset, int SortKey, std::initializer_list<Source::Image> Images) {
        Source M;
        M.Name = Name, M.Techset = Techset, M.SortKey = SortKey, M.Images = Images;
        return AdapterFor(Engine).Describe(M).Alpha;
    };
    const Source::Image Color{ "images/c.png", Role::Albedo, 0 };
    for (const char* Set : { "mc/eye#e6142445", "mc/skin#e6142445", "mc/skin_tension#e6142445", "mc/hair_opaque#e6142445" })
        Check(Of("T7", "mtl_c_gen_head_brow", Set, -1, { Color }) == AlphaMode::Opaque, "Black Ops III's skins and eyes are opaque");
    Check(Of("T7", "mtl_c_gen_hair", "mc/hair_alphatest#e6142445", -1, { Color }) != AlphaMode::Opaque, "Black Ops III's hair is cut");

    struct Game { const char* Engine; uint32_t Color, Opacity; };
    for (const Game& G : { Game{ "BO6", 82, 85 }, Game{ "BO7", 0x47, 0x4a }, Game{ "MW4", 0x47, 0x4a } })
    {
        const Source::Image C{ "images/c.png", Role::Unknown, G.Color }, O{ "images/o.png", Role::Unknown, G.Opacity };
        for (const char* Infrared : { "images/base_eye_infrared.png", "images/ximage_4ce9ccdb14b08173.png" })
            Check(Of(G.Engine, "m/eyes", "", 2, { C, O, { Infrared, Role::Unknown, 3 } }) == AlphaMode::Opaque, "an eye's veins are no cutout");
        Check(Of(G.Engine, "m/eyelashes", "", 2, { C, O }) == AlphaMode::Cutout, "lashes are cut by their opacity map");
    }
    return Failed;
}
