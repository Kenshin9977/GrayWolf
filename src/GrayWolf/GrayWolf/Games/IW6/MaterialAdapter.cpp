#include "stdafx.h"

#include "MaterialDescription.h"
#include "SettingsManager.h"

// Ghosts materials (MaterialDescription.h): colour (BC3; its alpha is often not a mask,
// so the cutout is only automatic when that alpha is two-valued), normal (BC5 signed, x,y), and
// the specular map, rgb the specular colour and alpha the gloss. EB529B4D is a detail map.
// Its pixel shaders (dps_10df733, dps_104f70d) read the normal map as two slopes, 2 n (`add r.xy,
// r.yx, r.yx`, then normalize(N + x T + y B)): written as the unit normal when "patchnormals" is on
// (GameGhosts::DecodePakImage); and they square the specular sample (gamma 2.0).
// Their light on it is Modern Warfare 2's and 3's (the 301 lit ones of common_core_dlc_updated_mp): the
// reflectance spec^2 * lerp(envMapParms.x, .y, (1 - |N.V|)^.z), the gloss g a Phong power exp2(9.3775 g) + 7
// (the description's range and bias: LegacySpecularAdapterImpl), the probe's mip 4.5 - 5 g.
namespace
{
    // What the technique set's name says (empty: another zone defines the material): the base layer (r0 opaque,
    // t0 alpha tested, b0 blended), an unlit set's test ("atest", "_ct_": a colour map tested), an additive
    // card, a distortion layer, whose colour map (a normal map) offsets the screen and is no colour
    void ReadTechset(const Materials::Source& M, Materials::Description& D)
    {
        const std::string& T = M.Techset;
        const auto Has = [&T](const char* Part) { return T.find(Part) != std::string::npos; };
        if (T.empty()) return;
        if (Has("distortion")) { D.Normal = D.Albedo, D.Decal = true; return; }
        if (Materials::AlphaFromTechset(T, D)) return;
        if (Has("_add_")) D.Additive = true, D.Alpha = Materials::AlphaMode::Blend;
        else if (Has("_atest_") || Has("_ct_")) D.Alpha = Materials::AlphaMode::Cutout;
    }

    class GhostsAdapter final : public Materials::SemanticAdapter
    {
    public:
        GhostsAdapter() : SemanticAdapter("ghosts", Materials::SpecularGlossTable()) {}
    protected:
        void Refine(const Materials::Source& M, Materials::Description& D, bool) const override
        {
            Materials::SlopeNormals(D, NormalSlope::Ghosts, Materials::NormalsPatched());
            if (!D.Roughness.Empty() && D.Roughness.Invert) D.GlossRange[0] = 2.0f, D.GlossRange[1] = 2.0f + 9.3775f, D.GlossBias = 30.0f;
            ReadTechset(M, D);
            if (D.Specular.Empty()) return;
            D.SpecularGamma = 2.0f;
            // F0 = spec^2 * envMapParms.x; a material another zone defines has no constants here: 0.2,
            // the commonest (404 of mp_conflict's 1 075). Not LegacySpecular: the map is a reflectance, and a
            // legacy one has no slot in a Black Ops III GDT (MaterialGdt.cpp)
            float E[4];
            D.SpecularScale = Materials::IwConstant(M, "envMapParms", E) ? std::clamp(E[0], 0.0f, 1.0f) : 0.2f;
        }
    };
    const GhostsAdapter Adapter;
    const Materials::AdapterRegistration Registered("IW6", Adapter);
}
