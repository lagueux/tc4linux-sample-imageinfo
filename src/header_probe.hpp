#pragma once

// Bounded header probes for metadata exiv2 does not expose: PNG pHYs / sRGB
// chunks and the JPEG JFIF APP0 density. They read only small structural
// headers through a positional reader, never pixel data.

#include <cstdint>
#include <functional>
#include <optional>
#include <span>

namespace imageinfo::probe {

inline constexpr std::size_t kMaxPngChunks = 256;
inline constexpr std::uint64_t kMaxPngWalkBytes = std::uint64_t{4} << 20U;
inline constexpr std::size_t kMaxJpegSegments = 64;
inline constexpr std::uint64_t kMaxJpegWalkBytes = std::uint64_t{1} << 20U;

// Reads up to out.size() bytes at `offset`; returns the count read (short at EOF).
using ReadAt = std::function<std::size_t(std::uint64_t offset, std::span<std::uint8_t> out)>;

[[nodiscard]] ReadAt fdReader(int fd);
[[nodiscard]] ReadAt spanReader(std::span<const std::uint8_t> bytes);

struct PngInfo {
    std::optional<double> dotsPerInch; // from pHYs with unit = metre
    bool srgbChunk = false;
};

// nullopt when the file is not a PNG. Walks chunk headers up to the first IDAT/IEND.
[[nodiscard]] std::optional<PngInfo> probePng(const ReadAt &read);

// Structural marker walk from SOI; dots per inch from a "JFIF\0" APP0 segment
// with units 1 (dpi) or 2 (dpcm). nullopt for non-JPEGs, units 0, or malformed input.
[[nodiscard]] std::optional<double> probeJfifDpi(const ReadAt &read);

} // namespace imageinfo::probe
