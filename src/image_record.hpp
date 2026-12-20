#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>

namespace imageinfo {

// Everything one header read yields for a file. Every member is optional:
// a missing or unreadable tag is nullopt and renders as a blank cell.
struct ImageRecord {
    std::optional<std::uint32_t> storedWidth;  // pixel dims as stored in the header
    std::optional<std::uint32_t> storedHeight;
    int exifOrientation = 1; // 1..8; anything else is treated as 1
    std::optional<std::int64_t> dpi;
    std::optional<std::string> colorProfile;
    std::optional<std::string> cameraMake;
    std::optional<std::string> cameraModel;
    std::optional<std::string> lens;
    std::optional<double> dateTakenUnix;
    std::optional<double> exposureSeconds;
    std::optional<double> fNumber;
    std::optional<double> focalLengthMm;
    std::optional<std::int64_t> iso;
};

// Loaded and NotImage are deterministic for a given file identity and are cached;
// CancelledOrTransient is never cached so a later request retries.
enum class LoadOutcome : std::uint8_t { Loaded, NotImage, CancelledOrTransient };

struct LoadResult {
    LoadOutcome outcome = LoadOutcome::CancelledOrTransient;
    std::shared_ptr<const ImageRecord> record; // set iff outcome == Loaded
};

// Reads one already-opened, verified regular file.
using Loader = std::function<LoadResult(int fd, std::stop_token stop)>;

} // namespace imageinfo
