#pragma once

// A loop over the machine's threads (the map writers')

#include <algorithm>
#include <atomic>
#include <functional>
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