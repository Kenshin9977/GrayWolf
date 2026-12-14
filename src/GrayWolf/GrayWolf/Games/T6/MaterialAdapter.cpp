#include "stdafx.h"

#include "MaterialDescription.h"
#include "SettingsManager.h"

// Black Ops II materials: colour, normal and a pre-PBR specular map (MaterialDescription.h, LegacySpecularAdapter),
// its alpha a gloss (the pixel shaders: specular power exp2(13 a), reflection mip 4 - 4 a, Lazarov's
// environment term of the gloss), its colour maps gamma 2.0 (the shaders square the colour and
// specular samples); the technique set's name says how the base layer draws. The normal map (BC5)
// is two slopes, s = 4.015748 v - 2.015748 (`mad r.xy, n.xy, l(4.015748), l(-2.015748)`, 659 of
// mp_castaway's pixel shaders): written as the unit normal when "patchnormals" is on (DiskGame.cpp).
namespace
{
    class Adapter final : public Materials::IAdapter
    {
    public:
        const char* Name() const override { return Inner().Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = Inner().Describe(M);
            Materials::SlopeNormals(D, NormalSlope::Bo2, SettingsManager::GetSetting("patchnormals", "true") == "true");
            return D;
        }
    private:
        static const Materials::IAdapter& Inner() { return Materials::LegacySpecularAdapter(false, true, Materials::LegacyGloss::Treyarch); }
    };
    const Adapter Bo2;
    const Materials::AdapterRegistration Registered("T6", Bo2);
}
