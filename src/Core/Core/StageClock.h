#pragma once

// Where the time of one piece of work goes, stage by stage (one asset's preview, from the click to
// what it shows; DiskGame::Export of picked assets). The work has one clock, moved on by whichever
// thread does it at the time, so that the stages add up to its length: a moment belongs to the
// innermost Stage open, and to "unexplained" when none is. A thread not working on a clock (On)
// costs nothing: its Stage does nothing.

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

class StageClock
{
public:
    using Time = std::chrono::steady_clock::time_point;
    static constexpr const char* Unexplained = "unexplained";

    explicit StageClock(Time From = std::chrono::steady_clock::now()) : Started(From), Mark(From) {}

    // The time since the last mark goes to the innermost stage open, else to the one named here
    void Lap(const std::string& Name);
    // What other threads did meanwhile (a pool decoding, while the work waits for it): told beside the
    // stages, not added to them
    void Beside(const std::string& Name, double Seconds);

    struct Row
    {
        std::string Name;
        double Seconds = 0;
        bool Aside = false;   // Beside's
    };
    // The stages in the order they were met, the unexplained rest last but for Beside's
    std::vector<Row> Rows() const;
    double Seconds() const;   // from the start to the last mark
    // "0.532 s = open 0.001 + bank tables 0.450 + ... + unexplained 0.003 (beside: encoding 0.020)"
    std::string Text() const;

    // This thread works on C while it lives (null: on none)
    class On
    {
    public:
        explicit On(std::shared_ptr<StageClock> C);
        ~On();
        On(const On&) = delete;
        On& operator=(const On&) = delete;

    private:
        std::shared_ptr<StageClock> Before;
    };
    static const std::shared_ptr<StageClock>& Current();

    // A stage of the work this thread does; one within another takes its time from it
    class Stage
    {
    public:
        explicit Stage(std::string Name);
        ~Stage();
        Stage(const Stage&) = delete;
        Stage& operator=(const Stage&) = delete;

    private:
        std::shared_ptr<StageClock> C;
    };

private:
    void AddLocked(const std::string& Name, Time Now);
    mutable std::mutex Lock;
    Time Started, Mark;
    std::vector<std::string> Open;   // the stages open, the innermost last
    std::vector<Row> Stages;
};
