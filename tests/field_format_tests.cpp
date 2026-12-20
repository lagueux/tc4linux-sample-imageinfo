#include "field_format.hpp"
#include "test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

using namespace imageinfo::format;
using Catch::Approx;

TEST_CASE("rendered dimensions swap for EXIF orientations 5-8", "[format]") {
    for (int tag = 1; tag <= 4; ++tag) {
        CHECK(renderedDimensions(64, 48, tag) == std::pair<std::uint32_t, std::uint32_t>{64, 48});
    }
    for (int tag = 5; tag <= 8; ++tag) {
        CHECK(renderedDimensions(64, 48, tag) == std::pair<std::uint32_t, std::uint32_t>{48, 64});
    }
    CHECK(renderedDimensions(64, 48, 0) == std::pair<std::uint32_t, std::uint32_t>{64, 48});
    CHECK(renderedDimensions(64, 48, 9) == std::pair<std::uint32_t, std::uint32_t>{64, 48});
    CHECK(renderedDimensions(64, 48, -3) == std::pair<std::uint32_t, std::uint32_t>{64, 48});
}

TEST_CASE("orientation names come from rendered dimensions", "[format]") {
    CHECK(orientationName(100, 50) == "Landscape");
    CHECK(orientationName(50, 100) == "Portrait");
    CHECK(orientationName(50, 50) == "Square");
    const auto [w, h] = renderedDimensions(64, 48, 6);
    CHECK(orientationName(w, h) == "Portrait");
}

TEST_CASE("megapixels: numeric value plus one-decimal display", "[format]") {
    CHECK(megapixels(4032, 3024) == Approx(12.192768));
    CHECK(megapixelsDisplay(megapixels(4032, 3024)) == "12.2 MP");
    CHECK(megapixelsDisplay(0.04) == "0.0 MP");
    const double huge = megapixels(std::numeric_limits<std::uint32_t>::max(),
                                   std::numeric_limits<std::uint32_t>::max());
    CHECK(std::isfinite(huge));
    CHECK(huge > 1.8e13);
}

TEST_CASE("exposure range and display", "[format]") {
    CHECK(exposureDisplay(1.0 / 8000) == "1/8000 s");
    CHECK(exposureDisplay(1.0 / 250) == "1/250 s");
    CHECK(exposureDisplay(1.0 / 3) == "1/3 s");
    CHECK(exposureDisplay(0.3) == "1/3 s");
    CHECK(exposureDisplay(0.4) == "0.4 s");
    CHECK(exposureDisplay(0.5) == "0.5 s");
    CHECK(exposureDisplay(2.5) == "2.5 s");
    CHECK(exposureDisplay(30.0) == "30 s");
    CHECK(validExposure(1e-7));
    CHECK(exposureDisplay(1e-7) == "1/10000000 s");
    CHECK(validExposure(86400.0));
    CHECK(exposureDisplay(86400.0) == "86400 s");
    CHECK_FALSE(validExposure(0.0));      // 0/1
    CHECK_FALSE(validExposure(-0.5));
    CHECK_FALSE(validExposure(1e-12));
    CHECK_FALSE(validExposure(100000.0));
    CHECK_FALSE(validExposure(std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(validExposure(std::numeric_limits<double>::infinity())); // 1/0 as a double
}

TEST_CASE("APEX conversions are bounded", "[format]") {
    REQUIRE(exposureFromApex(8.0).has_value());
    CHECK(*exposureFromApex(8.0) == Approx(1.0 / 256));
    CHECK_FALSE(exposureFromApex(1000.0).has_value());
    CHECK_FALSE(exposureFromApex(-1000.0).has_value());
    CHECK_FALSE(exposureFromApex(std::numeric_limits<double>::quiet_NaN()).has_value());
    REQUIRE(fNumberFromApex(3.0).has_value());
    CHECK(*fNumberFromApex(3.0) == Approx(2.8284).epsilon(0.001));
    CHECK_FALSE(fNumberFromApex(100.0).has_value());
}

TEST_CASE("aperture, focal length and dpi", "[format]") {
    CHECK(apertureDisplay(2.8) == "f/2.8");
    CHECK(apertureDisplay(8.0) == "f/8");
    CHECK(apertureDisplay(11.0) == "f/11");
    CHECK_FALSE(validFNumber(0.0));
    CHECK_FALSE(validFNumber(1000.0));
    CHECK(focalLengthDisplay(50.0) == "50 mm");
    CHECK(focalLengthDisplay(4.2) == "4.2 mm");
    CHECK(focalLengthDisplay(4.0) == "4 mm");
    CHECK_FALSE(validFocalLength(0.0));
    CHECK_FALSE(validFocalLength(20000.0));
    CHECK(dpiFrom(299.72) == 300);
    CHECK_FALSE(dpiFrom(0.0).has_value());
    CHECK_FALSE(dpiFrom(1e9).has_value());
}

TEST_CASE("EXIF dates with an offset are exact UTC", "[format][date]") {
    CHECK(parseExifDateTime("2024:05:17 14:30:05", "", "+02:00") == Approx(1715949005.0));
    CHECK(parseExifDateTime("2024:05:17 14:30:05", "25", "+02:00") == Approx(1715949005.25));
    CHECK(parseExifDateTime("2024:05:17 10:00:00", "", "-05:30") == Approx(1715959800.0));
    CHECK(parseExifDateTime("2024:05:17 14:30:05", "123456789999", "+00:00") ==
          Approx(1715956205.123456789));
}

TEST_CASE("EXIF date validation", "[format][date]") {
    CHECK_FALSE(parseExifDateTime("0000:00:00 00:00:00", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("", "", "").has_value());
    CHECK_FALSE(parseExifDateTime("    :  :     :  :  ", "", "").has_value());
    CHECK_FALSE(parseExifDateTime("2024-05-17 14:30:05", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("2024:13:01 00:00:00", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("2023:02:30 00:00:00", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("2023:02:29 00:00:00", "", "+00:00").has_value());
    CHECK(parseExifDateTime("2024:02:29 00:00:00", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("2024:05:17 24:00:00", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("2024:05:17 14:30:05 junk", "", "+00:00").has_value());
    // A trailing NUL (EXIF ASCII terminator) is tolerated.
    CHECK(parseExifDateTime(std::string("2024:05:17 14:30:05\0", 20), "", "+02:00") ==
          Approx(1715949005.0));
    // Leap second clamps to :59.
    CHECK(parseExifDateTime("2016:12:31 23:59:60", "", "+00:00") == Approx(1483228799.0));
}

TEST_CASE("EXIF date year range is 1900..2260", "[format][date]") {
    CHECK(parseExifDateTime("2260:12:31 23:59:59", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("2261:01:01 00:00:00", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("2500:01:01 00:00:00", "", "+00:00").has_value());
    CHECK_FALSE(parseExifDateTime("1899:12:31 23:59:59", "", "+00:00").has_value());
    CHECK(parseExifDateTime("1900:01:01 00:00:00", "", "+00:00") == Approx(-2208988800.0));
}

TEST_CASE("pre-1970 dates are valid negative seconds", "[format][date]") {
    CHECK(parseExifDateTime("1969:12:31 23:59:59", "", "+00:00") == Approx(-1.0));
    CHECK(parseExifDateTime("1950:06:15 12:00:00", "", "+00:00") == Approx(-616852800.0));
}

// Mutates TZ: single-threaded by construction (no worker threads in this test case,
// and catch_discover_tests runs every test case in its own process).
TEST_CASE("local-time dates disambiguate mktime() == -1", "[format][date][tz]") {
    const imageinfo::test::ScopedTimeZone utc("UTC");
    CHECK(parseExifDateTime("1969:12:31 23:59:59") == Approx(-1.0));
    CHECK(parseExifDateTime("1970:01:01 00:00:00") == Approx(0.0));
    CHECK(parseExifDateTime("2024:05:17 12:30:05") == Approx(1715949005.0));
    // A malformed offset is ignored (local time is used), not fatal.
    CHECK(parseExifDateTime("2024:05:17 12:30:05", "", "+15:00") == Approx(1715949005.0));
    CHECK(parseExifDateTime("2024:05:17 12:30:05", "", "bogus") == Approx(1715949005.0));
}

TEST_CASE("text sanitising", "[format]") {
    CHECK(sanitizeText("Canon") == "Canon");
    CHECK(sanitizeText(std::string("Canon\0\0\0\0", 9)) == "Canon");
    CHECK(sanitizeText("  NIKON CORPORATION  ") == "NIKON CORPORATION");
    CHECK(sanitizeText("a\tb\nc") == "a b c");
    CHECK(sanitizeText("x\x01y\x7Fz") == "xyz");
    CHECK(sanitizeText("Caf\xC3\xA9") == "Caf\xC3\xA9");      // valid UTF-8 kept
    CHECK(sanitizeText("Caf\xE9") == "Caf\xC3\xA9");          // Latin-1 upgraded
    CHECK_FALSE(sanitizeText("   ").has_value());
    CHECK_FALSE(sanitizeText("").has_value());
    CHECK_FALSE(sanitizeText(std::string("\0abc", 4)).has_value());
    const auto capped = sanitizeText(std::string(300, 'x'));
    REQUIRE(capped.has_value());
    CHECK(capped->size() == kMaxTextCodePoints);
}
