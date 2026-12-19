#pragma once

// The normal maps of the DXT5nm games: CoD4, World at War, Black Ops, CoD Online, MW2 and MW3 keep
// a normal map's X in alpha and its Y in green (DXT5, red and blue copies of green or unused).
// Their format says nothing (DXT5 holds colour and specular maps too); the GfxImage's semantic
// does: TS_NORMAL_MAP (5) on every image their materials use as normalMap and on no other.
// Measured 2026-11-12 over mp_shipment (CoD4, 48), mp_dome (WaW, 37 + the code image
// $identitynormalmap, semantic 0, a flat grey), mp_nuked (BO1, 37), firingrange (CODOL, 41),
// so_crossing_so_bridge (MW2, 31) and so_ied_berlin (MW3, 79).
// Their lit pixel shaders read X and Y as slopes, not as a unit vector's: x = 4.08 a - 2.08,
// y = 4.06452 g - 2.06452, the normal normalize(x, y, 1) (NormalSlope::IwDxt5nm; every sm2/sm3
// variant of the six games, 2026-12-13, issue #12).

#include "CoDAssetType.h"
#include "MaterialDescription.h"
#include "SettingsManager.h"

#include <cstdint>
#include <string>

namespace StoredNormals
{
    constexpr uint8_t NormalMapSemantic = 5;   // TS_NORMAL_MAP

    inline bool Patching() { return SettingsManager::GetSetting("patchnormals", "true") == "true"; }

    // When "patchnormals" is on, an image of the normal map semantic is written as the unit normal
    // the game lights with (ImagePatch::Normal_Slope_Iw): true when it is. The code image
    // $identitynormalmap (semantic 0, 129 128 129 128: the slopes -0.03, -0.02) too, since the
    // sidecar reads every normal map of these games as written
    inline bool Patch(XImageDDS* Dds, uint8_t Semantic, const std::string& Name = std::string())
    {
        if (Dds == nullptr || (Semantic != NormalMapSemantic && Name != "$identitynormalmap") || !Patching()) return false;
        Dds->ImagePatchType = ImagePatch::Normal_Slope_Iw;
        return true;
    }

    // A material sidecar's normal as the file is written: "xyz" once Patch made it the unit normal
    // (the live readers' too), "slope" (as stored, x in alpha) when it is not (NormalsPatched)
    class Adapter final : public Materials::IAdapter
    {
    public:
        explicit Adapter(const Materials::IAdapter& Inner) : Inner(Inner) {}
        const char* Name() const override { return Inner.Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = Inner.Describe(M);
            Materials::SlopeNormals(D, NormalSlope::IwDxt5nm, Materials::NormalsPatched());
            return D;
        }
    private:
        const Materials::IAdapter& Inner;
    };
}
