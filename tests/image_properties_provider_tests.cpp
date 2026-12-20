#include "field_ids.hpp"
#include "image_info_content_provider.hpp"
#include "image_properties_provider.hpp"
#include "test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <stdexcept>
#include <thread>

#include <sys/stat.h>
#include <unistd.h>

using namespace imageinfo;
using namespace tc4::pluginsdk;
using Catch::Approx;

namespace {

std::optional<FieldValue> valueOf(ImagePropertiesProvider &provider, const std::string &field,
                                  const std::string &fixtureName) {
    return provider.value(field, test::fixture(fixtureName), {});
}

std::string textOf(const std::optional<FieldValue> &v) {
    REQUIRE(v.has_value());
    REQUIRE(std::holds_alternative<Text>(*v));
    return std::get<Text>(*v).value;
}

Decimal decimalOf(const std::optional<FieldValue> &v) {
    REQUIRE(v.has_value());
    REQUIRE(std::holds_alternative<Decimal>(*v));
    return std::get<Decimal>(*v);
}

std::int64_t numberOf(const std::optional<FieldValue> &v) {
    REQUIRE(v.has_value());
    REQUIRE(std::holds_alternative<Number>(*v));
    return std::get<Number>(*v).value;
}

} // namespace

TEST_CASE("descriptors: 12 imageinfo.* fields, zero built-in collisions", "[provider][namespace]") {
    const auto &fields = ImagePropertiesProvider::descriptors();
    REQUIRE(fields.size() == 12);
    const std::regex pattern(R"(^imageinfo\.[A-Za-z0-9]+$)");
    for (const auto &f : fields) {
        INFO(f.id.value);
        CHECK(std::regex_match(f.id.value, pattern));
        CHECK_FALSE(f.id.value.starts_with("img."));
        CHECK_FALSE(f.id.value.starts_with("fs."));
        CHECK_FALSE(f.id.value.starts_with("fileinfo."));
        CHECK_FALSE(f.displayName.empty());
    }
    // The 13 tc4linux built-in img.* ids must never appear.
    for (const char *builtin : {"img.dimensions", "img.width", "img.height", "img.orientation",
                                "img.megapixels", "img.aspectRatio", "img.dpi", "img.colorModel",
                                "img.colorProfile", "img.bitDepth", "img.hasAlpha", "img.format",
                                "img.frameCount"}) {
        for (const auto &f : fields) {
            CHECK(f.id.value != builtin);
        }
    }
    const auto kindOf = [&](const std::string &id) {
        for (const auto &f : fields) {
            if (f.id.value == id) {
                return f.kind;
            }
        }
        FAIL("missing " << id);
        return FieldKind::Text;
    };
    CHECK(kindOf("imageinfo.dpi") == FieldKind::Number);
    CHECK(kindOf("imageinfo.colorProfile") == FieldKind::Text);
    CHECK(kindOf("imageinfo.dateTaken") == FieldKind::Date);
    CHECK(kindOf("imageinfo.exposureTime") == FieldKind::Decimal);
    CHECK(kindOf("imageinfo.aperture") == FieldKind::Decimal);
    CHECK(kindOf("imageinfo.iso") == FieldKind::Number);
    CHECK(kindOf("imageinfo.focalLength") == FieldKind::Decimal);
    CHECK(kindOf("imageinfo.orientation") == FieldKind::Text);
    CHECK(kindOf("imageinfo.megapixels") == FieldKind::Decimal);

    const ImageInfoContentProvider adapter;
    CHECK(adapter.fields() == fields);
}

TEST_CASE("EXIF JPEG: every field, orientation honours tag 6", "[provider]") {
    ImagePropertiesProvider p;
    const std::string f = "photo-orient6.jpg";
    CHECK(textOf(valueOf(p, "imageinfo.cameraMake", f)) == "TC4 Sample");
    CHECK(textOf(valueOf(p, "imageinfo.cameraModel", f)) == "ImageInfo Cam 1");
    CHECK(textOf(valueOf(p, "imageinfo.lens", f)) == "TC4 24-70mm F2.8");
    CHECK(textOf(valueOf(p, "imageinfo.orientation", f)) == "Portrait"); // stored 64x48 landscape
    CHECK(numberOf(valueOf(p, "imageinfo.dpi", f)) == 300);
    CHECK(numberOf(valueOf(p, "imageinfo.iso", f)) == 400);

    const auto exposure = decimalOf(valueOf(p, "imageinfo.exposureTime", f));
    CHECK(exposure.value == Approx(0.004));
    CHECK(exposure.display == "1/250 s");
    const auto aperture = decimalOf(valueOf(p, "imageinfo.aperture", f));
    CHECK(aperture.value == Approx(2.8));
    CHECK(aperture.display == "f/2.8");
    const auto focal = decimalOf(valueOf(p, "imageinfo.focalLength", f));
    CHECK(focal.value == Approx(50.0));
    CHECK(focal.display == "50 mm");
    const auto mp = decimalOf(valueOf(p, "imageinfo.megapixels", f));
    CHECK(mp.value == Approx(0.003072));
    CHECK(mp.display == "0.0 MP");

    const auto date = valueOf(p, "imageinfo.dateTaken", f);
    REQUIRE(date.has_value());
    REQUIRE(std::holds_alternative<Date>(*date));
    CHECK(std::get<Date>(*date).unixSeconds == Approx(1715949005.25));
    CHECK_FALSE(valueOf(p, "imageinfo.colorProfile", f).has_value());
}

TEST_CASE("PNG: DPI, ICC profile, megapixels sort value plus display", "[provider]") {
    ImagePropertiesProvider p;
    const std::string f = "scan-4032x3024.png";
    CHECK(numberOf(valueOf(p, "imageinfo.dpi", f)) == 300);
    CHECK(textOf(valueOf(p, "imageinfo.colorProfile", f)) == "sRGB built-in");
    CHECK(textOf(valueOf(p, "imageinfo.orientation", f)) == "Landscape");
    const auto mp = decimalOf(valueOf(p, "imageinfo.megapixels", f));
    CHECK(mp.value == Approx(12.192768));
    CHECK(mp.display == "12.2 MP");
    for (const char *exifOnly : {"imageinfo.cameraMake", "imageinfo.lens", "imageinfo.dateTaken",
                                 "imageinfo.exposureTime", "imageinfo.iso"}) {
        CHECK_FALSE(valueOf(p, exifOnly, f).has_value());
    }
}

TEST_CASE("JFIF dpcm JPEG and sRGB chunk PNG", "[provider]") {
    ImagePropertiesProvider p;
    CHECK(numberOf(valueOf(p, "imageinfo.dpi", "photo-jfif-dpcm.jpg")) == 300);
    CHECK(textOf(valueOf(p, "imageinfo.orientation", "photo-jfif-dpcm.jpg")) == "Square");
    CHECK(textOf(valueOf(p, "imageinfo.colorProfile", "srgb-chunk.png")) == "sRGB");
}

TEST_CASE("non-images, corrupt files and odd paths are blank", "[provider]") {
    ImagePropertiesProvider p;
    for (const char *name : {"not-an-image.txt", "garbage.jpg", "truncated.jpg"}) {
        for (const auto &spec : kFieldSpecs) {
            INFO(name << " " << spec.id);
            CHECK_FALSE(valueOf(p, std::string(spec.id), name).has_value());
        }
    }
    CHECK_FALSE(p.value("imageinfo.dpi", "/nonexistent/path/x.jpg", {}).has_value());
    CHECK_FALSE(p.value("imageinfo.dpi", "relative/photo.jpg", {}).has_value());
    CHECK_FALSE(p.value("imageinfo.dpi", "", {}).has_value());
    CHECK_FALSE(p.value("imageinfo.dpi", TC4_IMAGEINFO_FIXTURES_DIR, {}).has_value()); // directory
    CHECK_FALSE(valueOf(p, "imageinfo.unknown", "photo-orient6.jpg").has_value());
    CHECK_FALSE(valueOf(p, "img.width", "photo-orient6.jpg").has_value());
}

TEST_CASE("a FIFO returns blank immediately instead of hanging", "[provider]") {
    const test::TempDir dir;
    const auto fifo = dir.path() / "pipe.jpg";
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
    ImagePropertiesProvider p;
    const auto before = std::chrono::steady_clock::now();
    CHECK_FALSE(p.value("imageinfo.dpi", fifo, {}).has_value());
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(1));
}

TEST_CASE("an unreadable file is blank", "[provider]") {
    if (::geteuid() == 0) {
        SKIP("root can read mode-000 files");
    }
    const test::TempDir dir;
    const auto file = dir.path() / "locked.jpg";
    std::filesystem::copy_file(test::fixture("photo-orient6.jpg"), file);
    std::filesystem::permissions(file, std::filesystem::perms::none);
    ImagePropertiesProvider p;
    CHECK_FALSE(p.value("imageinfo.cameraMake", file, {}).has_value());
}

TEST_CASE("a rewritten file is re-read (new identity)", "[provider]") {
    const test::TempDir dir;
    const auto file = dir.path() / "photo.jpg";
    std::filesystem::copy_file(test::fixture("photo-orient6.jpg"), file);
    ImagePropertiesProvider p;
    CHECK(textOf(p.value("imageinfo.orientation", file, {})) == "Portrait");
    std::filesystem::copy_file(test::fixture("scan-4032x3024.png"), file,
                               std::filesystem::copy_options::overwrite_existing);
    CHECK(textOf(p.value("imageinfo.orientation", file, {})) == "Landscape");
}

TEST_CASE("12 fields on one file cost one load; cancellation skips the loader", "[provider]") {
    std::atomic<int> calls{0};
    const Loader counting = [&](int fd, std::stop_token stop) {
        ++calls;
        return ImagePropertiesProvider::defaultLoader()(fd, stop);
    };
    ImagePropertiesProvider p(counting);
    for (const auto &spec : kFieldSpecs) {
        static_cast<void>(valueOf(p, std::string(spec.id), "photo-orient6.jpg"));
    }
    CHECK(calls == 1);

    std::stop_source stop;
    stop.request_stop();
    CHECK_FALSE(p.value("imageinfo.dpi", test::fixture("scan-4032x3024.png"), stop.get_token()).has_value());
    CHECK(calls == 1);
}

TEST_CASE("a cancelled read does not poison the next read of a valid image", "[provider]") {
    std::atomic<int> calls{0};
    const Loader cancelOnce = [&](int fd, std::stop_token stop) -> LoadResult {
        if (++calls == 1) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        }
        return ImagePropertiesProvider::defaultLoader()(fd, stop);
    };
    ImagePropertiesProvider p(cancelOnce);
    CHECK_FALSE(valueOf(p, "imageinfo.orientation", "photo-orient6.jpg").has_value());
    CHECK(textOf(valueOf(p, "imageinfo.orientation", "photo-orient6.jpg")) == "Portrait");
}

TEST_CASE("the SDK adapter never lets an exception escape", "[provider]") {
    const Loader throwing = [](int, std::stop_token) -> LoadResult { throw std::runtime_error("boom"); };
    ImageInfoContentProvider adapter(throwing);
    NoHostServices services;
    CHECK_FALSE(adapter
                    .value(FieldId{.value = "imageinfo.dpi"}, test::fixture("photo-orient6.jpg").string(),
                           services)
                    .has_value());
    ImageInfoContentProvider real;
    const auto v = real.value(FieldId{.value = "imageinfo.iso"}, test::fixture("photo-orient6.jpg").string(),
                              services);
    REQUIRE(v.has_value());
    CHECK(std::get<Number>(*v).value == 400);
}

TEST_CASE("shape() handles records with missing data", "[provider]") {
    ImageRecord empty;
    for (const auto &spec : kFieldSpecs) {
        CHECK_FALSE(ImagePropertiesProvider::shape(spec.id, empty).has_value());
    }
    ImageRecord bad;
    bad.exposureSeconds = 0.0;
    bad.fNumber = -1.0;
    bad.focalLengthMm = 1e9;
    bad.storedWidth = 10;
    CHECK_FALSE(ImagePropertiesProvider::shape("imageinfo.exposureTime", bad).has_value());
    CHECK_FALSE(ImagePropertiesProvider::shape("imageinfo.aperture", bad).has_value());
    CHECK_FALSE(ImagePropertiesProvider::shape("imageinfo.focalLength", bad).has_value());
    CHECK_FALSE(ImagePropertiesProvider::shape("imageinfo.megapixels", bad).has_value());
}
