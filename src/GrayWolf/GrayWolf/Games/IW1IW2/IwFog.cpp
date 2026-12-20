#include "stdafx.h"

#include "IwFog.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace IW12
{
namespace
{
    bool Word(char C) { return std::isalnum((unsigned char)C) != 0 || C == '_'; }
    void NoSpaces(std::string& S)
    {
        std::erase_if(S, [](char C) { return std::isspace((unsigned char)C) != 0; });
    }

    // the script in lower case, without its comments (line, block, developer) and its strings' text
    std::string Live(const std::string& S)
    {
        std::string Out;
        for (size_t I = 0; I < S.size();)
        {
            const char N = I + 1 < S.size() ? S[I + 1] : ' ';
            if (S[I] == '"')
            {
                size_t E = I + 1;
                while (E < S.size() && S[E] != '"' && S[E] != '\n') E++;
                Out += ' ', I = E + 1;
            }
            else if (S[I] == '/' && N == '/') I = (std::min)(S.find('\n', I), S.size());
            else if (S[I] == '/' && (N == '*' || N == '#'))
            {
                const size_t E = S.find(std::string(1, N) + '/', I + 2);
                Out += ' ', I = E == std::string::npos ? S.size() : E + 2;
            }
            else Out += (char)std::tolower((unsigned char)S[I++]);
        }
        return Out;
    }

    // the next "Name(" at or after At: the index past its parenthesis, npos if none
    size_t Find(const std::string& S, const std::string& Name, size_t At)
    {
        for (size_t I = S.find(Name, At); I != std::string::npos; I = S.find(Name, I + 1))
        {
            if (I > 0 && Word(S[I - 1])) continue;
            const size_t P = S.find_first_not_of(" \t\r\n", I + Name.size());
            if (P != std::string::npos && S[P] == '(') return P + 1;
        }
        return std::string::npos;
    }

    // the body of the function Name
    std::string Body(const std::string& S, const std::string& Name)
    {
        for (size_t I = Find(S, Name, 0); I != std::string::npos; I = Find(S, Name, I))
        {
            const size_t Close = S.find(')', I);
            const size_t Open = Close == std::string::npos ? Close : S.find_first_not_of(" \t\r\n", Close + 1);
            if (Open == std::string::npos || S[Open] != '{') continue;
            int Depth = 1;
            size_t E = Open + 1;
            for (; E < S.size() && Depth > 0; E++) Depth += S[E] == '{' ? 1 : S[E] == '}' ? -1 : 0;
            return S.substr(Open + 1, E - Open - 1);
        }
        return {};
    }

    bool Number(const std::string& X, double& Out)
    {
        char* End = nullptr;
        Out = std::strtod(X.c_str(), &End);
        return !X.empty() && End == X.c_str() + X.size();
    }

    // an argument: a number, a / b, or a variable the body sets to a number; casts dropped
    bool Value(std::string X, const std::string& In, double& Out)
    {
        for (const std::string Cast : { "(float)", "(int)" })
            for (size_t I; (I = X.find(Cast)) != std::string::npos;) X.erase(I, Cast.size());
        if (const size_t Slash = X.find('/'); Slash != std::string::npos)
        {
            double A = 0, B = 0;
            if (!Value(X.substr(0, Slash), In, A) || !Value(X.substr(Slash + 1), In, B) || B == 0) return false;
            Out = A / B;
            return true;
        }
        if (Number(X, Out)) return true;
        if (X.empty() || !std::all_of(X.begin(), X.end(), Word)) return false;
        for (size_t I = In.find(X); I != std::string::npos; I = In.find(X, I + 1))
        {
            const size_t Eq = In.find_first_not_of(" \t", I + X.size());
            if ((I > 0 && (Word(In[I - 1]) || In[I - 1] == '.')) || Eq == std::string::npos || In[Eq] != '=') continue;
            std::string V = In.substr(Eq + 1, (std::min)(In.find(';', Eq), In.size()) - Eq - 1);
            NoSpaces(V);
            if (Number(V, Out)) return true;
        }
        return false;
    }

    // the calls of Name whose Count first arguments are known, each with its time after them (none: 0)
    std::vector<std::vector<double>> Calls(const std::string& In, const char* Name, size_t Count)
    {
        std::vector<std::vector<double>> Out;
        for (size_t I = Find(In, Name, 0); I != std::string::npos; I = Find(In, Name, I))
        {
            std::string Args = In.substr(I, (std::min)(In.find(';', I), In.size()) - I);
            Args.erase((std::min)(Args.rfind(')'), Args.size()));
            NoSpaces(Args);
            std::vector<double> V;
            bool Known = true;
            for (size_t At = 0; At < Args.size() && V.size() <= Count;)
            {
                const size_t Comma = (std::min)(Args.find(',', At), Args.size());
                double X = 0;
                const bool Ok = Value(Args.substr(At, Comma - At), In, X);
                if (!Ok && V.size() < Count) Known = false;
                V.push_back(Ok ? X : 1);   // (an unknown time is not "at once")
                At = Comma + 1;
            }
            if (!Known || V.size() < Count) continue;
            V.resize(Count + 1, 0.0);
            Out.push_back(V);
        }
        return Out;
    }

    bool FogOf(const std::string& In, bool AtOnce, Maps::Fog& Out)
    {
        auto Exp = Calls(In, "setexpfog", 4), Cull = Calls(In, "setcullfog", 5);
        std::erase_if(Exp, [&](const auto& V) { return V[0] <= 0 || (AtOnce && V.back() != 0); });
        std::erase_if(Cull, [&](const auto& V) { return V[1] <= V[0] || (AtOnce && V.back() != 0); });
        if (Exp.empty() && Cull.empty()) return false;
        const std::vector<double>& V = Exp.empty() ? Cull.front() : AtOnce ? Exp.front() : Exp.back();
        Out = {};
        Out.Set = Out.Display = true;
        if (Exp.empty()) Out.Start = (float)V[0], Out.End = (float)V[1];
        else Out.HalfDistance = (float)(std::log(2.0) / V[0]);   // e^(-density d)
        for (int I = 0; I < 3; I++) Out.Color[I] = (float)V[(Exp.empty() ? 2 : 1) + I];
        return true;
    }
}

bool StandingFog(const std::string& Script, Maps::Fog& Out)
{
    const std::string S = Live(Script), Main = Body(S, "main");
    if (FogOf(Main, false, Out)) return true;
    for (size_t I = 0; I < Main.size(); I++)
    {
        if (!Word(Main[I])) continue;
        size_t E = I;
        while (E < Main.size() && Word(Main[E])) E++;
        const size_t P = Main.find_first_not_of(" \t", E);
        // a function of this script: not another's (file::name), nor main itself
        const bool Own = (I == 0 || Main[I - 1] != ':') && P != std::string::npos && Main[P] == '(';
        if (const std::string Name = Main.substr(I, E - I); Own && Name != "main" && FogOf(Body(S, Name), true, Out)) return true;
        I = E;
    }
    return false;
}
}
