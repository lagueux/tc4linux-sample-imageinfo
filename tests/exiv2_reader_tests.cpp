#include "exiv2_compat.hpp"
#include "exiv2_reader.hpp"
#include "exiv2_reader_detail.hpp"
#include "exiv2_runtime.hpp"
#include "test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <unistd.h>

using namespace imageinfo;
using Catch::Approx;

namespace {

LoadResult readFixture(const std::string &name) {
    const int fd = ::open(test::fixture(name).c_str(), O_RDONLY | O_CLOEXEC);
    REQUIRE(fd >= 0);
    auto result = readImageRecord(fd, {});
    ::close(fd);
    return result;
}

} // namespace

TEST_CASE("numberAt guards count and denominator", "[reader]") {
    ensureExiv2Runtime();
    Exiv2::ExifData exif;
    exif["Exif.Photo.FocalLength"] = Exiv2::URational(50, 0);
    exif["Exif.Photo.ExposureTime"] = Exiv2::URational(1, 250);
    exif["Exif.Photo.ShutterSpeedValue"] = Exiv2::Rational(-3, 1);
    exif["Exif.Image.Orientation"] = std::uint16_t{6};
    const Exiv2::Exifdatum empty(Exiv2::ExifKey("Exif.Photo.FNumber"));

    CHECK_FALSE(exiv2compat::numberAt(*exif.findKey(Exiv2::ExifKey("Exif.Photo.FocalLength"))).has_value());
    CHECK(exiv2compat::numberAt(*exif.findKey(Exiv2::ExifKey("Exif.Photo.ExposureTime"))) == Approx(0.004));
    CHECK(exiv2compat::numberAt(*exif.findKey(Exiv2::ExifKey("Exif.Photo.ShutterSpeedValue"))) ==
          Approx(-3.0));
    CHECK(exiv2compat::intAt(*exif.findKey(Exiv2::ExifKey("Exif.Image.Orientation"))) == 6);
    CHECK_FALSE(exiv2compat::numberAt(empty).has_value());
    CHECK_FALSE(exiv2compat::intAt(empty).has_value());
    CHECK_FALSE(exiv2compat::numberAt(*exif.findKey(Exiv2::ExifKey("Exif.Photo.ExposureTime")), 1).has_value());
}

TEST_CASE("one corrupt tag blanks only its own field", "[reader]") {
    ensureExiv2Runtime();
    Exiv2::ExifData exif;
    exif["Exif.Image.Make"] = "TC4 Sample";
    exif["Exif.Image.XResolution"] = Exiv2::URational(300, 1);
    exif["Exif.Image.ResolutionUnit"] = std::uint16_t{2};
    exif["Exif.Photo.FocalLength"] = Exiv2::URational(50, 0);       // den 0
    exif["Exif.Photo.ExposureTime"] = Exiv2::URational(1, 0);       // den 0
    exif["Exif.Photo.FNumber"] = Exiv2::URational(0, 1);            // f/0
    exif["Exif.Photo.DateTimeOriginal"] = "2500:01:01 00:00:00";    // out of range
    exif["Exif.Photo.DateTimeDigitized"] = "2024:05:17 14:30:05";   // fallback
    exif["Exif.Photo.OffsetTimeDigitized"] = "+02:00";
    exif["Exif.Photo.SubSecTimeDigitized"] = "5";
    exif["Exif.Photo.SubSecTimeOriginal"] = "9";                    // must not pair with Digitized
    exif["Exif.Image.Orientation"] = std::uint16_t{42};             // invalid -> 1

    ImageRecord record;
    const auto extras = detail::fillFromExif(exif, record);
    CHECK(record.cameraMake == "TC4 Sample");
    CHECK(record.dpi == 300);
    CHECK_FALSE(record.focalLengthMm.has_value());
    CHECK_FALSE(record.exposureSeconds.has_value());
    CHECK_FALSE(record.fNumber.has_value());
    CHECK(record.exifOrientation == 1);
    REQUIRE(record.dateTakenUnix.has_value());
    CHECK(*record.dateTakenUnix == Approx(1715949005.5));
    CHECK_FALSE(extras.colorSpaceSrgb);
}

TEST_CASE("extreme exposure rationals resolve blank", "[reader]") {
    ensureExiv2Runtime();
    struct Case {
        std::uint32_t num;
        std::uint32_t den;
        bool valid;
    };
    for (const auto &c : {Case{0, 1, false}, Case{1, 0, false}, Case{1, 1000000000, false},
                          Case{100000, 1, false}, Case{1, 10000000, true}, Case{86400, 1, true}}) {
        Exiv2::ExifData exif;
        exif["Exif.Photo.ExposureTime"] = Exiv2::URational(c.num, c.den);
        ImageRecord record;
        detail::fillFromExif(exif, record);
        CHECK(record.exposureSeconds.has_value() == c.valid);
    }
    // 1e-12 cannot be written as a uint32 rational; the range guard is covered in format tests.
}

TEST_CASE("DPI honours ResolutionUnit", "[reader]") {
    ensureExiv2Runtime();
    Exiv2::ExifData cm;
    cm["Exif.Image.XResolution"] = Exiv2::URational(118, 1);
    cm["Exif.Image.ResolutionUnit"] = std::uint16_t{3};
    ImageRecord a;
    detail::fillFromExif(cm, a);
    CHECK(a.dpi == 300);

    Exiv2::ExifData none;
    none["Exif.Image.XResolution"] = Exiv2::URational(72, 1);
    none["Exif.Image.ResolutionUnit"] = std::uint16_t{1};
    ImageRecord b;
    detail::fillFromExif(none, b);
    CHECK_FALSE(b.dpi.has_value());
}

TEST_CASE("reader: EXIF JPEG fixture", "[reader]") {
    const auto r = readFixture("photo-orient6.jpg");
    REQUIRE(r.outcome == LoadOutcome::Loaded);
    const auto &rec = *r.record;
    CHECK(rec.storedWidth == 64U);
    CHECK(rec.storedHeight == 48U);
    CHECK(rec.exifOrientation == 6);
    CHECK(rec.dpi == 300);
    CHECK(rec.cameraMake == "TC4 Sample");
    CHECK(rec.cameraModel == "ImageInfo Cam 1");
    CHECK(rec.lens == "TC4 24-70mm F2.8");
    REQUIRE(rec.dateTakenUnix.has_value());
    CHECK(*rec.dateTakenUnix == Approx(1715949005.25));
    CHECK(rec.exposureSeconds == Approx(0.004));
    CHECK(rec.fNumber == Approx(2.8));
    CHECK(rec.iso == 400);
    CHECK(rec.focalLengthMm == Approx(50.0));
    CHECK_FALSE(rec.colorProfile.has_value());
}

TEST_CASE("reader: PNG fixture with pHYs and iCCP", "[reader]") {
    const auto r = readFixture("scan-4032x3024.png");
    REQUIRE(r.outcome == LoadOutcome::Loaded);
    CHECK(r.record->storedWidth == 4032U);
    CHECK(r.record->storedHeight == 3024U);
    CHECK(r.record->dpi == 300);
    CHECK(r.record->colorProfile == "sRGB built-in");
    CHECK_FALSE(r.record->cameraMake.has_value());
}

TEST_CASE("reader: sRGB chunk and JFIF density fallbacks", "[reader]") {
    const auto srgb = readFixture("srgb-chunk.png");
    REQUIRE(srgb.outcome == LoadOutcome::Loaded);
    CHECK(srgb.record->colorProfile == "sRGB");

    const auto jfif = readFixture("photo-jfif-dpcm.jpg");
    REQUIRE(jfif.outcome == LoadOutcome::Loaded);
    CHECK(jfif.record->dpi == 300);
    CHECK_FALSE(jfif.record->cameraMake.has_value());
}

TEST_CASE("reader: XMP fixture parses", "[reader][xmp]") {
    const auto r = readFixture("xmp-custom-ns.jpg");
    REQUIRE(r.outcome == LoadOutcome::Loaded);
    CHECK(r.record->cameraMake == "TC4 Sample");
    CHECK(r.record->storedWidth == 16U);
}

TEST_CASE("reader: non-images and corrupt headers are NotImage", "[reader]") {
    for (const char *name : {"not-an-image.txt", "garbage.jpg", "truncated.jpg"}) {
        INFO(name);
        const auto r = readFixture(name);
        CHECK(r.outcome != LoadOutcome::Loaded);
        CHECK(r.outcome == LoadOutcome::NotImage);
    }
}

TEST_CASE("reader: a cancelled request does not start a read", "[reader]") {
    const int fd = ::open(test::fixture("photo-orient6.jpg").c_str(), O_RDONLY | O_CLOEXEC);
    REQUIRE(fd >= 0);
    std::stop_source stop;
    stop.request_stop();
    CHECK(readImageRecord(fd, stop.get_token()).outcome == LoadOutcome::CancelledOrTransient);
    ::close(fd);
}
