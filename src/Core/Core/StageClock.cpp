#include "stdafx.h"

#include "StageClock.h"

#include <algorithm>
#include <cstdio>

namespace
{
    using Clock = std::chrono::steady_clock;

    std::shared_ptr<StageClock>& Mine()
    {
        thread_local std::shared_ptr<StageClock> C;
        return C;
    }
}

const std::shared_ptr<StageClock>& StageClock::Current() { return Mine(); }

StageClock::On::On(std::shared_ptr<StageClock> C) : Before(std::exchange(Mine(), std::move(C))) {}
StageClock::On::~On() { Mine() = std::move(Before); }

void StageClock::AddLocked(const std::string& Name, Time Now)
{
    const double S = std::chrono::duration<double>(Now - Mark).count();
    Mark = Now;
    const auto It = std::find_if(Stages.begin(), Stages.end(), [&](const Row& R) { return !R.Aside && R.Name == Name; });
    if (It != Stages.end()) It->Seconds += S;
    else Stages.push_back({ Name, S });
}

void StageClock::Lap(const std::string& Name)
{
    std::lock_guard<std::mutex> L(Lock);
    AddLocked(Open.empty() ? Name : Open.back(), Clock::now());
}

void StageClock::Beside(const std::string& Name, double Seconds)
{
    std::lock_guard<std::mutex> L(Lock);
    const auto It = std::find_if(Stages.begin(), Stages.end(), [&](const Row& R) { return R.Aside && R.Name == Name; });
    if (It != Stages.end()) It->Seconds += Seconds;
    else Stages.push_back({ Name, Seconds, true });
}

StageClock::Stage::Stage(std::string Name) : C(Mine())
{
    if (!C) return;
    std::lock_guard<std::mutex> L(C->Lock);
    C->AddLocked(C->Open.empty() ? std::string(Unexplained) : C->Open.back(), Clock::now());
    C->Open.push_back(std::move(Name));
}

StageClock::Stage::~Stage()
{
    if (!C) return;
    std::lock_guard<std::mutex> L(C->Lock);
    C->AddLocked(C->Open.back(), Clock::now());
    C->Open.pop_back();
}

std::vector<StageClock::Row> StageClock::Rows() const
{
    std::lock_guard<std::mutex> L(Lock);
    std::vector<Row> Out = Stages;
    const auto Rank = [](const Row& R) { return R.Aside ? 2 : R.Name == Unexplained ? 1 : 0; };
    std::stable_sort(Out.begin(), Out.end(), [&](const Row& A, const Row& B) { return Rank(A) < Rank(B); });
    return Out;
}

double StageClock::Seconds() const
{
    std::lock_guard<std::mutex> L(Lock);
    return std::chrono::duration<double>(Mark - Started).count();
}

std::string StageClock::Text() const
{
    const auto Fixed = [](double V) {
        char B[32];
        snprintf(B, sizeof(B), "%.3f", V);
        return std::string(B);
    };
    std::string Sum, Aside;
    for (const Row& R : Rows())
    {
        std::string& To = R.Aside ? Aside : Sum;
        To += (To.empty() ? "" : R.Aside ? ", " : " + ") + R.Name + " " + Fixed(R.Seconds);
    }
    return Fixed(Seconds()) + " s = " + Sum + (Aside.empty() ? "" : " (beside: " + Aside + ")");
}
