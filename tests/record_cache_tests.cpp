#include "record_cache.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <latch>
#include <mutex>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace imageinfo;
using namespace std::chrono_literals;

namespace {

FileIdentity key(std::uint64_t inode, std::int64_t mtime = 1) {
    return FileIdentity{.device = 1, .inode = inode, .size = 100, .mtimeNs = mtime, .ctimeNs = mtime};
}

LoadResult loaded(int marker) {
    auto record = std::make_shared<ImageRecord>();
    record->iso = marker;
    return {LoadOutcome::Loaded, record};
}

// A gate the test opens to release blocked loaders.
class Gate {
  public:
    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        cv_.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] { return open_; });
    }

  private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool open_ = false;
};

} // namespace

TEST_CASE("LRU evicts the least recently used entry", "[cache]") {
    RecordCache cache(2);
    std::atomic<int> calls{0};
    const Loader load = [&](int, std::stop_token) {
        return loaded(++calls);
    };
    const std::stop_source live;
    cache.getOrLoad(key(1), -1, live.get_token(), load);
    cache.getOrLoad(key(2), -1, live.get_token(), load);
    cache.getOrLoad(key(1), -1, live.get_token(), load); // touch 1
    cache.getOrLoad(key(3), -1, live.get_token(), load); // evicts 2
    CHECK(calls == 3);
    CHECK(cache.size() == 2);
    cache.getOrLoad(key(1), -1, live.get_token(), load);
    CHECK(calls == 3);
    cache.getOrLoad(key(2), -1, live.get_token(), load);
    CHECK(calls == 4);
}

TEST_CASE("a changed file identity misses the cache", "[cache]") {
    RecordCache cache;
    int calls = 0;
    const Loader load = [&](int, std::stop_token) { return loaded(++calls); };
    const std::stop_source live;
    cache.getOrLoad(key(1, 1), -1, live.get_token(), load);
    cache.getOrLoad(key(1, 1), -1, live.get_token(), load);
    cache.getOrLoad(key(1, 2), -1, live.get_token(), load);
    CHECK(calls == 2);
}

TEST_CASE("NotImage is cached, CancelledOrTransient and throws are not", "[cache]") {
    RecordCache cache;
    const std::stop_source live;
    int calls = 0;
    const Loader notImage = [&](int, std::stop_token) {
        ++calls;
        return LoadResult{LoadOutcome::NotImage, nullptr};
    };
    CHECK(cache.getOrLoad(key(1), -1, live.get_token(), notImage).outcome == LoadOutcome::NotImage);
    CHECK(cache.getOrLoad(key(1), -1, live.get_token(), notImage).outcome == LoadOutcome::NotImage);
    CHECK(calls == 1);

    calls = 0;
    const Loader throwing = [&](int, std::stop_token) -> LoadResult {
        ++calls;
        throw std::runtime_error("boom");
    };
    CHECK(cache.getOrLoad(key(2), -1, live.get_token(), throwing).outcome ==
          LoadOutcome::CancelledOrTransient);
    CHECK(cache.getOrLoad(key(2), -1, live.get_token(), throwing).outcome ==
          LoadOutcome::CancelledOrTransient);
    CHECK(calls == 2);
}

TEST_CASE("single-flight: 16 concurrent requests run the loader once", "[cache][concurrency]") {
    RecordCache cache;
    std::atomic<int> calls{0};
    Gate gate;
    const Loader load = [&](int, std::stop_token) {
        ++calls;
        gate.wait();
        return loaded(7);
    };
    constexpr int kThreads = 16;
    std::latch started(kThreads);
    std::vector<LoadResult> results(kThreads);
    {
        std::vector<std::jthread> threads;
        for (int i = 0; i < kThreads; ++i) {
            threads.emplace_back([&, i] {
                started.count_down();
                results[static_cast<std::size_t>(i)] = cache.getOrLoad(key(1), -1, {}, load);
            });
        }
        started.wait();
        std::this_thread::sleep_for(50ms);
        gate.open();
    }
    CHECK(calls == 1);
    for (const auto &r : results) {
        REQUIRE(r.outcome == LoadOutcome::Loaded);
        CHECK(r.record->iso == 7);
    }
}

TEST_CASE("a cancelled follower wakes immediately while the leader is blocked", "[cache][concurrency]") {
    RecordCache cache;
    Gate gate;
    std::latch inLoader(1);
    const Loader load = [&](int, std::stop_token) {
        inLoader.count_down();
        gate.wait();
        return loaded(1);
    };
    std::jthread leader([&] { cache.getOrLoad(key(1), -1, {}, load); });
    inLoader.wait();

    std::stop_source followerStop;
    std::atomic<bool> returned{false};
    LoadResult followerResult;
    std::jthread follower([&] {
        followerResult = cache.getOrLoad(key(1), -1, followerStop.get_token(), load);
        returned = true;
    });
    std::this_thread::sleep_for(20ms);
    const auto before = std::chrono::steady_clock::now();
    followerStop.request_stop();
    follower.join();
    const auto elapsed = std::chrono::steady_clock::now() - before;
    CHECK(returned);
    CHECK(followerResult.outcome == LoadOutcome::CancelledOrTransient);
    CHECK(elapsed < 200ms);
    gate.open();
}

TEST_CASE("a cancelled leader does not poison an uncancelled waiter", "[cache][concurrency]") {
    RecordCache cache;
    std::stop_source leaderStop;
    std::atomic<int> calls{0};
    Gate gate;
    std::latch inLoader(1);
    const Loader load = [&](int, std::stop_token stop) -> LoadResult {
        const int call = ++calls;
        if (call == 1) {
            inLoader.count_down();
            gate.wait();
        }
        if (stop.stop_requested()) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        }
        return loaded(42);
    };

    LoadResult leaderResult;
    LoadResult followerResult;
    std::jthread leader([&] { leaderResult = cache.getOrLoad(key(1), -1, leaderStop.get_token(), load); });
    inLoader.wait();
    std::jthread follower([&] { followerResult = cache.getOrLoad(key(1), -1, {}, load); });
    std::this_thread::sleep_for(30ms);
    leaderStop.request_stop();
    gate.open();
    leader.join();
    follower.join();

    CHECK(leaderResult.outcome == LoadOutcome::CancelledOrTransient);
    REQUIRE(followerResult.outcome == LoadOutcome::Loaded);
    CHECK(followerResult.record->iso == 42);
    CHECK(calls == 2); // the follower became the new leader

    const auto third = cache.getOrLoad(key(1), -1, {}, load);
    CHECK(third.outcome == LoadOutcome::Loaded);
    CHECK(calls == 2); // served from cache
}

TEST_CASE("a cancelled lone leader does not poison later reads", "[cache]") {
    RecordCache cache;
    int calls = 0;
    const Loader load = [&](int, std::stop_token stop) -> LoadResult {
        ++calls;
        if (stop.stop_requested()) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        }
        return loaded(5);
    };
    std::stop_source cancelled;
    cancelled.request_stop();
    CHECK(cache.getOrLoad(key(1), -1, cancelled.get_token(), load).outcome ==
          LoadOutcome::CancelledOrTransient);
    CHECK(calls == 0); // pre-cancelled requests never start a load
    const auto next = cache.getOrLoad(key(1), -1, {}, load);
    CHECK(next.outcome == LoadOutcome::Loaded);
    CHECK(calls == 1);
}

TEST_CASE("stress: random cancellation never poisons or deadlocks", "[cache][concurrency]") {
    RecordCache cache(8);
    const Loader load = [](int, std::stop_token stop) -> LoadResult {
        std::this_thread::yield();
        if (stop.stop_requested()) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        }
        return loaded(9);
    };
    constexpr int kThreads = 16;
    constexpr int kIterations = 200;
    std::atomic<int> bad{0};
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                std::mt19937 rng(static_cast<unsigned>(t));
                for (int i = 0; i < kIterations; ++i) {
                    std::stop_source source;
                    const bool cancel = (rng() % 2U) == 0U;
                    std::jthread canceller;
                    if (cancel) {
                        canceller = std::jthread([&source] { source.request_stop(); });
                    }
                    const auto k = key(static_cast<std::uint64_t>(rng() % 12U));
                    const auto r = cache.getOrLoad(k, -1, source.get_token(), load);
                    if (canceller.joinable()) {
                        canceller.join();
                    }
                    if (!source.stop_requested() && r.outcome != LoadOutcome::Loaded) {
                        ++bad;
                    }
                }
            });
        }
    }
    CHECK(bad == 0);
}
