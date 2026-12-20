#include "record_cache.hpp"

#include <algorithm>
#include <functional>

namespace imageinfo {

std::size_t FileIdentityHash::operator()(const FileIdentity &key) const noexcept {
    std::size_t seed = 0;
    const auto mix = [&seed](std::uint64_t value) {
        seed ^= std::hash<std::uint64_t>{}(value) + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U);
    };
    mix(key.device);
    mix(key.inode);
    mix(static_cast<std::uint64_t>(key.size));
    mix(static_cast<std::uint64_t>(key.mtimeNs));
    mix(static_cast<std::uint64_t>(key.ctimeNs));
    return seed;
}

RecordCache::RecordCache(std::size_t capacity) : capacity_(std::max<std::size_t>(capacity, 1)) {}

std::size_t RecordCache::size() const {
    const std::scoped_lock lock(mutex_);
    return lru_.size();
}

const LoadResult *RecordCache::lruFind(const FileIdentity &key) {
    const auto found = index_.find(key);
    if (found == index_.end()) {
        return nullptr;
    }
    lru_.splice(lru_.begin(), lru_, found->second); // touch
    return &found->second->second;
}

void RecordCache::lruInsert(const FileIdentity &key, const LoadResult &result) {
    if (const auto found = index_.find(key); found != index_.end()) {
        found->second->second = result;
        lru_.splice(lru_.begin(), lru_, found->second);
        return;
    }
    lru_.emplace_front(key, result);
    try {
        index_.emplace(key, lru_.begin());
    } catch (...) {
        lru_.pop_front();
        throw;
    }
    while (lru_.size() > capacity_) {
        index_.erase(lru_.back().first);
        lru_.pop_back();
    }
}

LoadResult RecordCache::getOrLoad(const FileIdentity &key, int fd, std::stop_token stop,
                                  const Loader &load) {
    std::unique_lock lock(mutex_);
    for (;;) {
        if (stop.stop_requested()) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        }
        if (const auto *hit = lruFind(key)) {
            return *hit;
        }
        if (const auto it = inflight_.find(key); it != inflight_.end()) {
            // Follower: wait for the leader, waking at once if our request is cancelled.
            const auto flight = it->second;
            flight->cv.wait(lock, stop, [&flight] { return flight->done; });
            if (!flight->done) {
                return {LoadOutcome::CancelledOrTransient, nullptr};
            }
            if (flight->result.outcome != LoadOutcome::CancelledOrTransient) {
                return flight->result;
            }
            continue; // leader was cancelled / transient: retry, possibly as the new leader
        }

        // Leader.
        auto flight = std::make_shared<InFlight>();
        inflight_.emplace(key, flight);
        lock.unlock();
        LoadResult result;
        try {
            result = load(fd, stop);
        } catch (...) {
            result = {LoadOutcome::CancelledOrTransient, nullptr};
        }
        lock.lock();

        // Publish to followers no matter what happens next (even bad_alloc in
        // lruInsert): erase the in-flight entry, mark done, wake everyone.
        class Publish {
          public:
            Publish(RecordCache &cache, const FileIdentity &key, InFlight &flight)
                : cache_(cache), key_(key), flight_(flight) {}
            Publish(const Publish &) = delete;
            Publish &operator=(const Publish &) = delete;
            Publish(Publish &&) = delete;
            Publish &operator=(Publish &&) = delete;
            ~Publish() {
                cache_.inflight_.erase(key_);
                flight_.done = true;
                flight_.cv.notify_all();
            }

          private:
            RecordCache &cache_;
            const FileIdentity &key_;
            InFlight &flight_;
        };
        flight->result = result;
        const Publish publish(*this, key, *flight);
        if (result.outcome != LoadOutcome::CancelledOrTransient) {
            lruInsert(key, result); // never cache CancelledOrTransient
        }
        return result;
    }
}

} // namespace imageinfo
