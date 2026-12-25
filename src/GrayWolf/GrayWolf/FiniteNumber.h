#pragma once

// The one guard of the numbers an export's text files hold (a material's description, a GDT, a glTF):
// never a NaN or an infinity, which the program reading the file refuses (APE dropped a whole material
// for a gloss range that was not a number). A run counts what it replaced (numbers_not_finite).

#include <atomic>
#include <cmath>
#include <cstdint>

namespace FiniteNumber
{
    inline std::atomic<uint64_t> Replaced{ 0 };

    inline double Or(double V, double Else)
    {
        if (std::isfinite(V)) return V;
        Replaced++;
        return Else;
    }

    // Whether a pair of floats is a known range: its first not negative (what "not known" is), both numbers
    inline bool Range(const float (&R)[2])
    {
        if (std::isfinite(R[0]) && std::isfinite(R[1])) return R[0] >= 0.0f;
        Replaced++;
        return false;
    }
}
