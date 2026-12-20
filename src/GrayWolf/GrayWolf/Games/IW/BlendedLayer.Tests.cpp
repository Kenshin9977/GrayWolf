#include "stdafx.h"

// BlendedLayer's checks (run by `self-test`): technique sets of the games, and what their pixel shaders do.

#include "Games/IW/BlendedLayer.h"

#include <format>

int IwBlended::SelfTest(std::string& Failures)
{
    struct Case
    {
        const char* Techset;
        bool Fades;
    };
    const Case Cases[] = {
        { "wc_l_sm_b0c0", true },
        { "wc_l_sm_b0c0n0s0_nocast", true },                  // _nocast is not _nc
        { "wc_l_sm_b0c0_nc", false },                         // no vertex colour
        { "lpo_sm_vl_ndw_fog_lmpb_b0c0n0s0_vl", false },      // light in its place
        { "wc_l_sm_lmpb_ndw_b0c0v0n0sd0om0_nfwpf_frt_aat", false },   // a reveal map
        { "lmo_sm_lmpb_b0c0nl0sl0b1c1nl1sl1_vcl", false },    // a composite: its colour weighs the layers
        { "l_sm_lmpb_b0c0vl0nl0sld0_b1c1nl1sl1_nfwpf", false },
        { "wc_l_sm_r0c0n0", false },
        { "", false },
    };
    int Failed = 0;
    for (const Case& C : Cases)
        if (IwBlended::FadesByVertex(C.Techset) != C.Fades) Failed++, Failures += std::format("BlendedLayer: {} fades: {}\n", C.Techset, !C.Fades);
    return Failed;
}
