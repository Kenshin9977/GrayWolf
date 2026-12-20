#include "stdafx.h"

#include "VfxLayout.h"

#include "Games/BO7/VfxLayout.h"

#include <cstring>

// Modern Warfare 4's particle system: Black Ops 7's (Games/BO7/VfxLayout.cpp). Its exe's module name
// table (mw4_flat 0xc460980, char*[81]) is Black Ops 7's, name for name in the same order; the module
// descriptors after it (0x20 each, the data's size at +0x18) give Black Ops 7's sizes but for two:
// InitDecal 0x40 (0x30) and InitFXCompute 0x70 (0x60), whose data the mw4 tables read as such: its
// three programs 0x10 further on than Black Ops 7's (tables f20d9620, the campaign's f21b7be0).
// The 2026-12-04 update (build 26884249, cod.exe 0x6b0296ae; table 0xc7066c0, char*[82]) added one
// module, "Volumetric" (data 0x10, its descriptor at 0xc706960 + 73 * 0x20), at type 73 between
// WaterAdvection and TestAge: every type from 73 on is one more (the same modules of 47 zones read
// 72 -> 72, 73 -> 74, 75 -> 76, 77 -> 78, 80 -> 81 old -> new), every other size unchanged. The
// material moved 8 bytes earlier with the update (GameMW4::Material): its atlas too.
namespace
{
    // November's (and the campaign's): Black Ops 7's but for InitDecal and InitFXCompute
    Vfx::Layout Before()
    {
        Vfx::Layout V = BO7::VfxLayout();
        V.Game = "mw4";
        for (Vfx::Module& M : V.Modules)
        {
            // the decal's material list {pointer, i32 count} at 0x20 (Black Ops 7: 0x10; table 0x2089320)
            if (std::strcmp(M.Name, "InitDecal") == 0) M.Size = 0x40, M.AssetList = 0x20;
            else if (std::strcmp(M.Name, "InitFXCompute") == 0)
            {
                // the programs at 0x40, 0x48, 0x50, their counts u32 at 0x58, 0x5c, 0x60
                using T = Vfx::FieldType;
                M.Size = 0x70;
                M.Fields = { { "computeType", 4, T::U32 }, { "parameters", 8, T::F32, 14 }, { "program", 0x40, T::Bytes, 1, 0x58 },
                             { "program2", 0x48, T::Bytes, 1, 0x5c }, { "program3", 0x50, T::Bytes, 1, 0x60 } };
            }
        }
        return V;
    }
}

namespace MW4
{
const Vfx::Layout& VfxLayout()
{
    static const Vfx::Layout L = [] {
        Vfx::Layout V = Before();
        constexpr int Volumetric = 73;
        for (Vfx::Module& M : V.Modules)
            if (M.Id >= Volumetric) M.Id++;
        Vfx::Module M;
        M.Id = Volumetric, M.Name = "Volumetric", M.Size = 0x10;
        V.Modules.push_back(std::move(M));
        // a material's atlas: rows u8 0x68, columns u8 0x69 (Black Ops 7's 0x70, 0x71)
        V.MaterialAtlasRows = 0x68, V.MaterialAtlasCols = 0x69;
        return V;
    }();
    return L;
}

const Vfx::Layout& CampaignVfxLayout()
{
    static const Vfx::Layout L = Before();
    return L;
}
}
