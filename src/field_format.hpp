#pragma once

// Pure, locale-independent formatting and parsing helpers. No I/O, no exiv2.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace imageinfo::format {

// Accepted ranges; values outside resolve blank.
inline constexpr double kMinExposureSeconds = 1e-7;
inline constexpr double kMaxExposureSeconds = 86400.0;
inline constexpr double kMinFNumber = 0.5;
inline constexpr double kMaxFNumber = 256.0;
inline constexpr double kMaxFocalLengthMm = 10000.0;
inline constexpr double kMinDpi = 1.0;
inline constexpr double kMaxDpi = 100000.0;
inline constexpr std::int64_t kMinIso = 1;
inline constexpr std::int64_t kMaxIso = 10'000'000;
// The host sorts dates as int64 nanoseconds, which overflow in April 2262.
inline constexpr int kMinYear = 1900;
inline constexpr int kMaxYear = 2260;
inline constexpr std::size_t kMaxTextCodePoints = 256;

// Width/height as the image renders: EXIF orientations 5..8 swap the axes.
// Orientation values outside 1..8 are treated as 1.
[[nodiscard]] std::pair<std::uint32_t, std::uint32_t>
renderedDimensions(std::uint32_t storedWidth, std::uint32_t storedHeight, int exifOrientation);

// "Landscape" / "Portrait" / "Square" from rendered dimensions.
[[nodiscard]] std::string orientationName(std::uint32_t width, std::uint32_t height);

[[nodiscard]] double megapixels(std::uint32_t width, std::uint32_t height);
[[nodiscard]] std::string megapixelsDisplay(double mp); // "12.2 MP"

[[nodiscard]] bool validExposure(double seconds);
[[nodiscard]] std::string exposureDisplay(double seconds); // < 0.4 s: "1/250 s"; else "0.5 s", "2.5 s"
[[nodiscard]] bool validFNumber(double f);
[[nodiscard]] std::string apertureDisplay(double f); // "f/2.8", "f/8"
[[nodiscard]] bool validFocalLength(double mm);
[[nodiscard]] std::string focalLengthDisplay(double mm); // "50 mm", "4.2 mm"
[[nodiscard]] std::optional<std::int64_t> dpiFrom(double dotsPerInch);

// APEX conversions (EXIF ShutterSpeedValue / ApertureValue); nullopt when out of range.
[[nodiscard]] std::optional<double> exposureFromApex(double shutterSpeedValue);
[[nodiscard]] std::optional<double> fNumberFromApex(double apertureValue);

// "%.1f" with a trailing ".0" removed.
[[nodiscard]] std::string trimmedOneDecimal(double value);

// EXIF "YYYY:MM:DD HH:MM:SS" plus optional SubSecTime digits and OffsetTime
// "+HH:MM". With an offset the result is exact UTC; without one the wall clock is
// read as local time. Years outside kMinYear..kMaxYear and malformed input -> nullopt.
[[nodiscard]] std::optional<double> parseExifDateTime(std::string_view dateTime,
                                                      std::string_view subSeconds = {},
                                                      std::string_view offset = {});

// Valid UTF-8 passes through, anything else is read as Latin-1; control characters
// are dropped, whitespace trimmed, length capped. Empty result -> nullopt.
[[nodiscard]] std::optional<std::string> sanitizeText(std::string_view raw);

} // namespace imageinfo::format
