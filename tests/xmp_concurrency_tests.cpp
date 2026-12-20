// Concurrent header reads through exiv2 and the Adobe XMP toolkit. The cache is
// bypassed (the loader is called directly) so parsing really runs in parallel.
// Run under TSan via the [xmp] / [concurrency] labels.

#include "exiv2_reader.hpp"
#include "exiv2_runtime.hpp"
#include "test_support.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

using namespace imageinfo;

namespace {

struct Snapshot {
    LoadOutcome outcome = LoadOutcome::CancelledOrTransient;
    std::optional<std::string> make;
    std::optional<std::uint32_t> width;
    std::optional<std::int64_t> dpi;
    std::optional<std::string> profile;
    friend bool operator==(const Snapshot &, const Snapshot &) = default;
};

Snapshot read(const std::string &name) {
    const int fd = ::open(test::fixture(name).c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return {};
    }
    const auto r = readImageRecord(fd, {});
    ::close(fd);
    Snapshot s;
    s.outcome = r.outcome;
    if (r.record) {
        s.make = r.record->cameraMake;
        s.width = r.record->storedWidth;
        s.dpi = r.record->dpi;
        s.profile = r.record->colorProfile;
    }
    return s;
}

} // namespace

TEST_CASE("ensureExiv2Runtime is safe from many threads at once", "[xmp][concurrency]") {
    std::vector<std::jthread> threads;
    for (int i = 0; i < 16; ++i) {
        threads.emplace_back([] { ensureExiv2Runtime(); });
    }
}

TEST_CASE("concurrent XMP + EXIF + PNG reads match the single-threaded baseline", "[xmp][concurrency]") {
    const std::vector<std::string> files{"xmp-custom-ns.jpg", "photo-orient6.jpg", "scan-4032x3024.png"};
    std::vector<Snapshot> baseline;
    for (const auto &f : files) {
        baseline.push_back(read(f));
        REQUIRE(baseline.back().outcome == LoadOutcome::Loaded);
    }
    REQUIRE(baseline[0].make == "TC4 Sample");

    constexpr int kThreads = 16;
    constexpr int kIterations = 50;
    std::atomic<int> mismatches{0};
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < kIterations; ++i) {
                    const auto index = static_cast<std::size_t>((t + i) % 3);
                    if (!(read(files[index]) == baseline[index])) {
                        ++mismatches;
                    }
                }
            });
        }
    }
    CHECK(mismatches == 0);
}
