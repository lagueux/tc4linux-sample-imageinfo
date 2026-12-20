#include "exiv2_reader.hpp"

#include "exiv2_compat.hpp"
#include "exiv2_reader_detail.hpp"
#include "exiv2_runtime.hpp"
#include "field_format.hpp"
#include "header_probe.hpp"
#include "icc_profile.hpp"

#include <array>
#include <cmath>
#include <new>
#include <string>
#include <string_view>

namespace imageinfo {
namespace detail {
namespace {

using exiv2compat::intAt;
using exiv2compat::numberAt;

const Exiv2::Exifdatum *find(const Exiv2::ExifData &exif, const char *key) {
    const auto it = exif.findKey(Exiv2::ExifKey(key));
    if (it == exif.end() || it->count() == 0) {
        return nullptr;
    }
    return &*it;
}

std::string stringOf(const Exiv2::ExifData &exif, const char *key) {
    const auto *datum = find(exif, key);
    return datum != nullptr ? datum->toString() : std::string{};
}

// Runs `read` and swallows anything it throws: one bad tag never spoils the rest.
template <typename Fn> void isolated(Fn &&read) noexcept {
    try {
        read();
    } catch (...) { // NOLINT(bugprone-empty-catch): a corrupt tag is a blank field
    }
}

bool plausibleLens(const std::string &lens) {
    if (lens.empty() || lens == "0" || lens == "----" || lens == "Unknown" || lens.front() == '(') {
        return false;
    }
    return lens.find_first_not_of("0123456789 .-") != std::string::npos;
}

} // namespace

ExifExtras fillFromExif(const Exiv2::ExifData &exif, ImageRecord &record) noexcept {
    ExifExtras extras;
    if (exif.empty()) {
        return extras;
    }
    isolated([&] {
        if (const auto *d = find(exif, "Exif.Image.Orientation")) {
            const auto v = intAt(*d);
            record.exifOrientation = (v && *v >= 1 && *v <= 8) ? static_cast<int>(*v) : 1;
        }
    });
    isolated([&] {
        const auto *x = find(exif, "Exif.Image.XResolution");
        if (x == nullptr) {
            return;
        }
        auto resolution = numberAt(*x);
        std::int64_t unit = 2; // EXIF default: inches
        if (const auto *u = find(exif, "Exif.Image.ResolutionUnit")) {
            unit = intAt(*u).value_or(0);
        }
        if (!resolution || (unit != 2 && unit != 3)) {
            return;
        }
        record.dpi = format::dpiFrom(unit == 3 ? *resolution * 2.54 : *resolution);
    });
    isolated([&] { record.cameraMake = format::sanitizeText(stringOf(exif, "Exif.Image.Make")); });
    isolated([&] { record.cameraModel = format::sanitizeText(stringOf(exif, "Exif.Image.Model")); });
    isolated([&] {
        auto lens = format::sanitizeText(stringOf(exif, "Exif.Photo.LensModel"));
        if (!lens || !plausibleLens(*lens)) {
            lens.reset();
            const auto it = Exiv2::lensName(exif);
            if (it != exif.end() && it->count() > 0) {
                lens = format::sanitizeText(it->print(&exif));
                if (lens && !plausibleLens(*lens)) {
                    lens.reset();
                }
            }
        }
        record.lens = lens;
    });
    isolated([&] {
        struct DateTags {
            const char *date;
            const char *subSec;
            const char *offset;
        };
        static constexpr std::array kDates{
            DateTags{"Exif.Photo.DateTimeOriginal", "Exif.Photo.SubSecTimeOriginal",
                     "Exif.Photo.OffsetTimeOriginal"},
            DateTags{"Exif.Photo.DateTimeDigitized", "Exif.Photo.SubSecTimeDigitized",
                     "Exif.Photo.OffsetTimeDigitized"},
            DateTags{"Exif.Image.DateTime", "Exif.Photo.SubSecTime", "Exif.Photo.OffsetTime"},
        };
        for (const auto &tags : kDates) {
            const std::string date = stringOf(exif, tags.date);
            if (date.empty()) {
                continue;
            }
            std::string subSec;
            std::string offset;
            isolated([&] { subSec = stringOf(exif, tags.subSec); });
            isolated([&] { offset = stringOf(exif, tags.offset); });
            if (const auto unix = format::parseExifDateTime(date, subSec, offset)) {
                record.dateTakenUnix = unix;
                return;
            }
        }
    });
    isolated([&] {
        if (const auto *d = find(exif, "Exif.Photo.ExposureTime")) {
            if (const auto t = numberAt(*d); t && format::validExposure(*t)) {
                record.exposureSeconds = t;
                return;
            }
        }
        if (const auto *d = find(exif, "Exif.Photo.ShutterSpeedValue")) {
            if (const auto apex = numberAt(*d)) {
                record.exposureSeconds = format::exposureFromApex(*apex);
            }
        }
    });
    isolated([&] {
        if (const auto *d = find(exif, "Exif.Photo.FNumber")) {
            if (const auto f = numberAt(*d); f && format::validFNumber(*f)) {
                record.fNumber = f;
                return;
            }
        }
        if (const auto *d = find(exif, "Exif.Photo.ApertureValue")) {
            if (const auto apex = numberAt(*d)) {
                record.fNumber = format::fNumberFromApex(*apex);
            }
        }
    });
    isolated([&] {
        const auto it = Exiv2::isoSpeed(exif);
        if (it == exif.end() || it->count() == 0) {
            return;
        }
        const auto number = numberAt(*it);
        if (!number) {
            return;
        }
        const auto iso = std::llround(*number);
        if (iso >= format::kMinIso && iso <= format::kMaxIso) {
            record.iso = iso;
        }
    });
    isolated([&] {
        if (const auto *d = find(exif, "Exif.Photo.FocalLength")) {
            if (const auto mm = numberAt(*d); mm && format::validFocalLength(*mm)) {
                record.focalLengthMm = mm;
            }
        }
    });
    isolated([&] {
        if (const auto *d = find(exif, "Exif.Photo.ColorSpace")) {
            extras.colorSpaceSrgb = intAt(*d) == 1;
        }
    });
    isolated([&] {
        if (const auto *d = find(exif, "Exif.Photo.PixelXDimension")) {
            if (const auto v = intAt(*d)) {
                extras.pixelX = exiv2compat::positive(*v);
            }
        }
        if (const auto *d = find(exif, "Exif.Photo.PixelYDimension")) {
            if (const auto v = intAt(*d)) {
                extras.pixelY = exiv2compat::positive(*v);
            }
        }
    });
    return extras;
}

} // namespace detail

LoadResult readImageRecord(int fd, std::stop_token stop) noexcept {
    try {
        ensureExiv2Runtime();
        if (stop.stop_requested()) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        }
        // Reopen exactly the inode the caller verified as a regular file.
        const std::string path = "/proc/self/fd/" + std::to_string(fd);
        exiv2compat::ImagePtr image;
        try {
            image = exiv2compat::openImage(path);
            if (!image) {
                return {LoadOutcome::NotImage, nullptr};
            }
            image->readMetadata();
        } catch (const std::bad_alloc &) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        } catch (...) {
            // exiv2 errors (unknown type, corrupt or truncated header) and other
            // content-driven exceptions are deterministic for this file identity.
            return {LoadOutcome::NotImage, nullptr};
        }

        auto record = std::make_shared<ImageRecord>();
        detail::isolated([&] { record->storedWidth = exiv2compat::pixelWidth(*image); });
        detail::isolated([&] { record->storedHeight = exiv2compat::pixelHeight(*image); });
        const auto extras = detail::fillFromExif(image->exifData(), *record);
        if (!record->storedWidth || !record->storedHeight) {
            if (extras.pixelX && extras.pixelY) {
                record->storedWidth = extras.pixelX;
                record->storedHeight = extras.pixelY;
            }
        }
        detail::isolated([&] {
            const auto icc = exiv2compat::iccBytes(*image);
            if (!icc.empty()) {
                record->colorProfile = icc::description(icc);
            }
        });

        bool pngSrgb = false;
        detail::isolated([&] {
            const auto read = probe::fdReader(fd);
            if (const auto png = probe::probePng(read)) {
                pngSrgb = png->srgbChunk;
                if (!record->dpi && png->dotsPerInch) {
                    record->dpi = format::dpiFrom(*png->dotsPerInch);
                }
            } else if (!record->dpi) {
                if (const auto jfif = probe::probeJfifDpi(read)) {
                    record->dpi = format::dpiFrom(*jfif);
                }
            }
        });
        if (!record->colorProfile && (pngSrgb || extras.colorSpaceSrgb)) {
            record->colorProfile = "sRGB";
        }
        return {LoadOutcome::Loaded, std::move(record)};
    } catch (...) {
        return {LoadOutcome::CancelledOrTransient, nullptr};
    }
}

} // namespace imageinfo
