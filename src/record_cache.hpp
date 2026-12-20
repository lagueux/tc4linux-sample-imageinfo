#pragma once

#include "image_record.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <stop_token>
#include <unordered_map>
#include <utility>

namespace imageinfo {

// Identity of one version of one file, taken from fstat() on the opened fd.
struct FileIdentity {
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::int64_t size = 0;
    std::int64_t mtimeNs = 0;
    std::int64_t ctimeNs = 0;
    friend bool operator==(const FileIdentity &, const FileIdentity &) = default;
};

struct FileIdentityHash {
    std::size_t operator()(const FileIdentity &key) const noexcept;
};

// Thread-safe bounded LRU of load results with single-flight loading:
// concurrent requests for one key run the loader once. Only Loaded and
// NotImage are cached; when a leader ends CancelledOrTransient, uncancelled
// followers retry (one becomes the new leader with its own live token).
class RecordCache {
  public:
    static constexpr std::size_t kDefaultCapacity = 256;

    explicit RecordCache(std::size_t capacity = kDefaultCapacity);

    // May throw only std::bad_alloc from bookkeeping; never leaves followers blocked.
    LoadResult getOrLoad(const FileIdentity &key, int fd, std::stop_token stop, const Loader &load);

    [[nodiscard]] std::size_t size() const;

  private:
    struct InFlight {
        bool done = false;
        LoadResult result;
        std::condition_variable_any cv;
    };
    using Entry = std::pair<FileIdentity, LoadResult>;

    // Requires mutex_ held.
    const LoadResult *lruFind(const FileIdentity &key);
    void lruInsert(const FileIdentity &key, const LoadResult &result);

    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::list<Entry> lru_; // front = most recently used
    std::unordered_map<FileIdentity, std::list<Entry>::iterator, FileIdentityHash> index_;
    std::unordered_map<FileIdentity, std::shared_ptr<InFlight>, FileIdentityHash> inflight_;
};

} // namespace imageinfo
