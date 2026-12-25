#include "stdafx.h"

#include "FiniteNumber.h"
#include "GdtWriter.h"

#include <cmath>
#include <cstdlib>

namespace Gdt
{
std::string Finite(const std::string& Value)
{
    // what printf writes of one: nan, -nan(ind), inf, -inf: all with an 'n' (a cheap first look)
    if (Value.find_first_of("nN") == std::string::npos) return Value;
    std::string Out;
    uint64_t Bad = 0;
    for (size_t At = 0; At < Value.size();)
    {
        const size_t End = std::min(Value.find(' ', At), Value.size());
        const std::string Word = Value.substr(At, End - At);
        char* Rest = nullptr;
        const double X = std::strtod(Word.c_str(), &Rest);
        if (Word.empty() || *Rest != '\0') return Value;   // a name, a path: not a number
        const bool Sound = std::isfinite(X);
        Bad += !Sound;
        Out += (At ? " " : "") + (Sound ? Word : std::string("0"));
        At = End + 1;
    }
    if (Bad == 0) return Value;
    FiniteNumber::Replaced += Bad;
    return Out;
}

std::string Entry(const std::string& Name, const std::string& Gdf, const Fields& Values, const char* Eol)
{
    std::string Out = "\t\"" + Name + "\" ( \"" + Gdf + "\" )" + Eol + "\t{" + Eol;
    for (const auto& [K, V] : Values) Out += "\t\t\"" + K + "\" \"" + Finite(V) + "\"" + Eol;
    return Out + "\t}" + Eol;
}

std::string Document(const std::vector<std::string>& Entries, const char* Eol)
{
    std::string Out = std::string("{") + Eol;
    for (const auto& E : Entries) Out += E;
    return Out + "}" + Eol;
}

std::string Path(const std::string& File)
{
    std::string Out;
    Out.reserve(File.size() + 8);
    for (const char C : File)
        if (C == '/' || C == '\\') Out += "\\\\";
        else Out += C;
    return Out;
}
}
