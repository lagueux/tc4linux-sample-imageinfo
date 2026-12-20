#pragma once

// Internal: exposed for unit tests only.

#include "exiv2_compat.hpp"
#include "image_record.hpp"

#include <cstdint>
#include <optional>

namespace imageinfo::detail {

struct ExifExtras {
    bool colorSpaceSrgb = false;            // Exif.Photo.ColorSpace == 1
    std::optional<std::uint32_t> pixelX;    // Exif.Photo.PixelXDimension
    std::optional<std::uint32_t> pixelY;    // Exif.Photo.PixelYDimension
};

// Fills every EXIF-derived member of `record`. Each tag is read in its own
// try/catch with count() and denominator guards, so one corrupt tag blanks only
// its own field. Never throws.
ExifExtras fillFromExif(const Exiv2::ExifData &exif, ImageRecord &record) noexcept;

} // namespace imageinfo::detail
