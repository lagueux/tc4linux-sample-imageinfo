#pragma once

#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace imageinfo::test {

inline std::filesystem::path fixture(const std::string &name) {
    return std::filesystem::path(TC4_IMAGEINFO_FIXTURES_DIR) / name;
}

inline std::vector<std::uint8_t> readBytes(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// A unique temporary directory removed on destruction.
class TempDir {
  public:
    TempDir() {
        std::random_device rd;
        const auto base = std::filesystem::temp_directory_path();
        for (int attempt = 0; attempt < 16; ++attempt) {
            auto candidate = base / ("imageinfo-test-" + std::to_string(rd()));
            if (std::filesystem::create_directory(candidate)) {
                path_ = candidate;
                return;
            }
        }
        throw std::runtime_error("cannot create temp dir");
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;
    TempDir(TempDir &&) = delete;
    TempDir &operator=(TempDir &&) = delete;
    [[nodiscard]] const std::filesystem::path &path() const { return path_; }

  private:
    std::filesystem::path path_;
};

// Sets TZ for the scope and restores the previous value. Only for
// single-threaded tests: setenv/tzset are not safe alongside other threads.
class ScopedTimeZone {
  public:
    explicit ScopedTimeZone(const char *zone) {
        if (const char *old = std::getenv("TZ")) {
            previous_ = std::string(old);
        }
        ::setenv("TZ", zone, 1);
        ::tzset();
    }
    ~ScopedTimeZone() {
        if (previous_) {
            ::setenv("TZ", previous_->c_str(), 1);
        } else {
            ::unsetenv("TZ");
        }
        ::tzset();
    }
    ScopedTimeZone(const ScopedTimeZone &) = delete;
    ScopedTimeZone &operator=(const ScopedTimeZone &) = delete;
    ScopedTimeZone(ScopedTimeZone &&) = delete;
    ScopedTimeZone &operator=(ScopedTimeZone &&) = delete;

  private:
    std::optional<std::string> previous_;
};

} // namespace imageinfo::test
