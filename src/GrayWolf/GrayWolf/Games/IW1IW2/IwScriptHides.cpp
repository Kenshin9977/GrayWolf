#include "stdafx.h"

#include "IwScriptHides.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <regex>
#include <sstream>

namespace IW12
{
namespace
{
    // the script in lower case without its comments (their line ends kept)
    std::string Uncommented(const std::string& S)
    {
        std::string Out;
        for (size_t I = 0; I < S.size();)
        {
            if (S.compare(I, 2, "//") == 0)
                I = (std::min)(S.find('\n', I), S.size());
            else if (S.compare(I, 2, "/*") == 0)
            {
                const size_t End = S.find("*/", I + 2);
                const size_t Next = End == std::string::npos ? S.size() : End + 2;
                Out.append((size_t)std::count(S.begin() + I, S.begin() + Next, '\n'), '\n');
                I = Next;
            }
            else
                Out += (char)std::tolower((unsigned char)S[I++]);
        }
        return Out;
    }
}

std::set<std::string> HiddenByScript(const std::string& Script)
{
    static const std::string Entities = R"re(getent(?:array)?\s*\(\s*"([^"]+)"\s*,\s*"targetname"\s*\))re";
    static const std::regex Function(R"(^(\w+)\s*\([^;]*\)\s*\{?\s*$)");
    static const std::regex Assigned(R"((\w+)\s*=\s*)" + Entities);
    static const std::regex Direct(Entities + R"(\s*hide\s*\()");
    static const std::regex ByName(R"((\w+)(?:\s*\[\s*\w+\s*\])?\s+hide\s*\()");
    static const std::regex Threaded(R"(array_thread\s*\(\s*)" + Entities + R"(\s*,\s*::\s*(\w+))");
    std::set<std::string> Out, Hiders;                      // Hiders: the functions hiding their self
    std::vector<std::pair<std::string, std::string>> Runs;   // targetname, the function its entities run
    std::map<std::string, std::string> Names;               // the function's variables -> targetname
    std::string In;
    bool Waited = false;
    std::istringstream Lines(Uncommented(Script));
    for (std::string Line; std::getline(Lines, Line);)
    {
        while (!Line.empty() && std::isspace((unsigned char)Line.back())) Line.pop_back();
        std::smatch M;
        if (!Line.empty() && !std::isspace((unsigned char)Line[0]) && std::regex_match(Line, M, Function))
        {
            In = M[1], Waited = false;
            Names.clear();
            continue;
        }
        if (Line.find("wait") != std::string::npos) Waited = true;   // wait, waittill, flag_wait
        const bool Hides = Line.find("hide") != std::string::npos;
        if (Line.find("getent") != std::string::npos)
        {
            if (std::regex_search(Line, M, Assigned)) Names[M[1]] = M[2];
            if (!Waited && std::regex_search(Line, M, Direct)) Out.insert(M[1]);
            if (!Waited && std::regex_search(Line, M, Threaded)) Runs.emplace_back(M[1], M[2]);
        }
        if (!Waited && Hides && std::regex_search(Line, M, ByName))
        {
            if (M[1] == "self") Hiders.insert(In);
            else if (const auto It = Names.find(M[1]); It != Names.end()) Out.insert(It->second);
        }
    }
    for (const auto& [Name, Run] : Runs)
        if (Hiders.count(Run)) Out.insert(Name);
    return Out;
}
}
