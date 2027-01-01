#pragma once

// A loop over the machine's threads (the map writers')

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace Maps
{
    // Fn(I, State&) for I below Count on the machine's threads, Batch at a time, each thread its own
    // State. Tick (when given) is told how many are done by the calling thread after each of its
    // batches; false from it stops the work (the batches running end): ParallelFor returns false.
    template <class State, class F>
    bool ParallelFor(size_t Count, size_t Batch, const F& Fn, const std::function<bool(size_t Done)>& Tick = {})
    {
        const size_t Threads = (std::max)(1u, (std::min)(std::thread::hardware_concurrency(), 16u));
        std::atomic<size_t> Next{ 0 }, Done{ 0 };
        std::atomic<bool> Stop{ false };
        const auto Work = [&](bool Calling) {
            State S{};
            for (size_t I; !Stop.load(std::memory_order_relaxed) && (I = Next.fetch_add(Batch)) < Count;)
            {
                const size_t End = (std::min)(I + Batch, Count);
                for (size_t J = I; J < End; J++) Fn(J, S);
                const size_t Now = Done.fetch_add(End - I) + (End - I);
                if (Calling && Tick && !Tick(Now)) Stop = true;
            }
        };
        std::vector<std::thread> Pool;
        for (size_t T = 1; T < (std::min)(Threads, (Count + Batch - 1) / Batch); T++) Pool.emplace_back(Work, false);
        Work(true);
        for (auto& T : Pool) T.join();
        return !Stop;
    }
}

// Work run by so many threads until each returns; the calling one tells how it goes (Tell) at once, then every 100 ms,
// and is back as soon as they are done (a preview's few files are: it waited out those 100 ms, twice for a model)
template <class F, class Said>
void RunTold(unsigned Threads, const F& Work, const Said& Tell)
{
    std::mutex Lock;
    std::condition_variable Ended;
    unsigned Left = Threads;
    std::vector<std::thread> Pool;
    for (unsigned I = 0; I < Threads; I++)
        Pool.emplace_back([&] {
            Work();
            const std::lock_guard<std::mutex> G(Lock);
            if (--Left == 0) Ended.notify_all();
        });
    for (bool Done = false; !Done;)
    {
        Tell();
        std::unique_lock<std::mutex> L(Lock);
        Done = Ended.wait_for(L, std::chrono::milliseconds(100), [&] { return Left == 0; });
    }
    for (std::thread& T : Pool) T.join();
}
