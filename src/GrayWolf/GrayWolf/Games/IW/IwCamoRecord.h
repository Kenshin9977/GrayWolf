#pragma once

#include "ByteView.h"
#include "Games/IW/IwCamoBook.h"

#include <cstdint>
#include <functional>
#include <string>

// The camo of Modern Warfare (2019) and Vanguard: up to three layers, each a colour, a normal/gloss/occlusion map and a
// mask, laid by the weapon's first UVs and moved by the game each frame. Read in the weapons' pixel shaders (the record
// they take of the worn camo, StructuredBuffer t48) and in the function filling that record (graywolf-tools
// docs/games/IW8, "Camos").
namespace IwCamoRecord
{
    using Json = IwCamoLook::Json;

    struct Layout
    {
        // the asset's fields, one value a layer
        int64_t Tint = 0x1c;             // u8[4]
        int64_t Reflectance = 0x28;      // u8: the colour's alpha x b0 + b1, unsigned bytes as 0 to 1
        int64_t Nog = 0x34;              // u8: the gloss likewise (b0, b1); b2: the normal's strength
        int64_t Placement = 0x40;        // f32[4]: UV scale, offset
        int64_t Rotation = 0x70;         // f32, radians
        int64_t CentredScale = 0xac;     // f32[2]: scale about the UV (0.5, 0.5)
        int64_t TurnTime = 0xc4;         // f32: ms a turn, 0 none
        int64_t ScrollTime = 0xd0;       // f32[2]: ms a UV unit, 0 none
        int64_t FlipbookTime = 0xe8;     // f32: ms the whole sheet
        int64_t Columns = 0xf4, Rows = 0xf7;   // u8: the sheet's
        int64_t MaskChannels = 0xfa;     // u8: the weapon mask's channel a layer is kept to, two bits each
        // the semantics of its images, the first layer's, the others' after it
        uint32_t Colour = 1, NogMap = 0x0a, Mask = 0x1c;
        // a byte b of those scales: (b + 1) / 256, or b / 255
        bool Of256 = true;
        // the gloss combined with the weapon's, its occlusion the lowest of both; false: both mixed
        bool Combines = false;
        uint32_t Flags = 0x22f;   // a weapon material's for a layer, nearly every one's
        // a weapon material's camo mask
        uint32_t WeaponMask = 0x7b;
    };
    const Layout& ModernWarfare2019();
    const Layout& Vanguard();

    // The camo at Pos into its JSON, as the camo kind writes it: each image's "usage" and "layer", "layers" (how each is
    // laid and moves)
    void Describe(const ByteView& Image, int64_t Pos, const Layout& L, Json& Out);

    // How a weapon's material lays the camo's layers, "" when as nearly all do: for each layer it takes "flags scale
    // scale offset offset" (IWMaterialBooks::Layout::Note, its materials' constants)
    std::string PlacesModernWarfare2019(const ByteView& Zone, int64_t Material, const std::function<int64_t(int64_t Field)>& At);
    std::string PlacesVanguard(const ByteView& Zone, int64_t Material, const std::function<int64_t(int64_t Field)>& At);
    // the same, by a material's name
    using Places = std::function<std::string(const std::string& Material)>;

    // What wears such a camo, for IwCamoBook. ByGame: each weapon offered the camos of its own game (Warzone's zones hold
    // three games')
    IwCamoBook::Maker Wears(const Layout& L, bool ByGame, Places Of);
    // a vehicle's camo, which no weapon wears
    bool OfVehicle(const std::string& Camo);
}
