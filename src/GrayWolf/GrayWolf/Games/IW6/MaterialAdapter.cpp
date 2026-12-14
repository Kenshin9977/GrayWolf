#include "stdafx.h"

#include "MaterialDescription.h"
#include "SettingsManager.h"

// Ghosts materials (MaterialDescription.h): colour (BC3; its alpha is often not a mask,
// so the cutout is only automatic when that alpha is two-valued), normal (BC5 signed, x,y), and
// the specular map, rgb the specular colour and alpha the gloss. EB529B4D is a detail map.
// Its pixel shaders (dps_10df733, dps_104f70d) read the normal map as two slopes, 2 n (`add r.xy,
// r.yx, r.yx`, then normalize(N + x T + y B)): written as the unit normal when "patchnormals" is on
// (GameGhosts::DecodePakImage); and they square the specular sample (gamma 2.0).
namespace
{
    class GhostsAdapter final : public Materials::SemanticAdapter
    {
    public:
        GhostsAdapter() : SemanticAdapter("ghosts", Materials::SpecularGlossTable()) {}
    protected:
        void Refine(const Materials::Source&, Materials::Description& D, bool) const override
        {
            Materials::SlopeNormals(D, NormalSlope::Ghosts, SettingsManager::GetSetting("patchnormals", "true") == "true");
            if (!D.Specular.Empty()) D.SpecularGamma = 2.0f;
        }
    };
    const GhostsAdapter Adapter;
    const Materials::AdapterRegistration Registered("IW6", Adapter);
}
