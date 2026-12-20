#include "header_probe.hpp"
#include "test_support.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

using namespace imageinfo::probe;
using Catch::Approx;

namespace {

using Bytes = std::vector<std::uint8_t>;

void append32(Bytes &b, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        b.push_back(static_cast<std::uint8_t>(v >> static_cast<unsigned>(shift)));
    }
}

void appendChunk(Bytes &b, std::string_view type, const Bytes &data, std::uint32_t declared = 0xFFFFFFFFU) {
    append32(b, declared == 0xFFFFFFFFU ? static_cast<std::uint32_t>(data.size()) : declared);
    b.insert(b.end(), type.begin(), type.end());
    b.insert(b.end(), data.begin(), data.end());
    append32(b, 0); // CRC (not verified)
}

Bytes pngSignature() { return {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'}; }

Bytes phys(std::uint32_t ppm, std::uint8_t unit) {
    Bytes d;
    append32(d, ppm);
    append32(d, ppm);
    d.push_back(unit);
    return d;
}

Bytes jpegWithApp0(std::uint8_t units, std::uint16_t density) {
    Bytes b{0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, units,
            static_cast<std::uint8_t>(density >> 8U), static_cast<std::uint8_t>(density),
            static_cast<std::uint8_t>(density >> 8U), static_cast<std::uint8_t>(density), 0x00, 0x00,
            0xFF, 0xD9};
    return b;
}

} // namespace

TEST_CASE("PNG pHYs in metres becomes dots per inch", "[probe]") {
    auto b = pngSignature();
    appendChunk(b, "IHDR", Bytes(13, 0));
    appendChunk(b, "pHYs", phys(11811, 1));
    appendChunk(b, "sRGB", Bytes{0});
    appendChunk(b, "IDAT", Bytes(4, 0));
    const auto info = probePng(spanReader(b));
    REQUIRE(info.has_value());
    REQUIRE(info->dotsPerInch.has_value());
    CHECK(*info->dotsPerInch == Approx(299.9994));
    CHECK(info->srgbChunk);
}

TEST_CASE("PNG pHYs edge cases", "[probe]") {
    SECTION("unknown unit is aspect only") {
        auto b = pngSignature();
        appendChunk(b, "pHYs", phys(11811, 0));
        CHECK_FALSE(probePng(spanReader(b))->dotsPerInch.has_value());
    }
    SECTION("pHYs after IDAT is ignored") {
        auto b = pngSignature();
        appendChunk(b, "IDAT", Bytes(4, 0));
        appendChunk(b, "pHYs", phys(11811, 1));
        CHECK_FALSE(probePng(spanReader(b))->dotsPerInch.has_value());
    }
    SECTION("an invalid chunk length stops the walk") {
        auto b = pngSignature();
        appendChunk(b, "tEXt", Bytes(4, 0), 0x80000000U);
        appendChunk(b, "pHYs", phys(11811, 1));
        CHECK_FALSE(probePng(spanReader(b))->dotsPerInch.has_value());
    }
    SECTION("more than kMaxPngChunks chunks stops the walk") {
        auto b = pngSignature();
        for (std::size_t i = 0; i < kMaxPngChunks + 4; ++i) {
            appendChunk(b, "tEXt", Bytes{});
        }
        appendChunk(b, "pHYs", phys(11811, 1));
        CHECK_FALSE(probePng(spanReader(b))->dotsPerInch.has_value());
    }
    SECTION("truncated chunk keeps earlier results") {
        auto b = pngSignature();
        appendChunk(b, "sRGB", Bytes{0});
        b.push_back(0x00);
        const auto info = probePng(spanReader(b));
        REQUIRE(info.has_value());
        CHECK(info->srgbChunk);
    }
    SECTION("not a PNG") {
        const Bytes b{'G', 'I', 'F', '8', '9', 'a', 0, 0};
        CHECK_FALSE(probePng(spanReader(b)).has_value());
    }
}

TEST_CASE("JPEG JFIF density via a structural marker walk", "[probe]") {
    CHECK(probeJfifDpi(spanReader(jpegWithApp0(1, 300))) == Approx(300.0));
    CHECK(probeJfifDpi(spanReader(jpegWithApp0(2, 118))) == Approx(299.72));
    CHECK_FALSE(probeJfifDpi(spanReader(jpegWithApp0(0, 1))).has_value());
    CHECK_FALSE(probeJfifDpi(spanReader(jpegWithApp0(1, 0))).has_value());
}

TEST_CASE("JPEG marker walk rejects malformed input", "[probe]") {
    SECTION("must start with SOI") {
        auto b = jpegWithApp0(1, 300);
        b[1] = 0xD9;
        CHECK_FALSE(probeJfifDpi(spanReader(b)).has_value());
    }
    SECTION("JFIF bytes inside another segment are not matched") {
        Bytes b{0xFF, 0xD8, 0xFF, 0xFE, 0x00, 0x14, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x01, 0x01,
                0x2C, 0x01, 0x2C, 0, 0, 0, 0, 0, 0, 0xFF, 0xD9};
        CHECK_FALSE(probeJfifDpi(spanReader(b)).has_value());
    }
    SECTION("fill bytes and RSTn are handled") {
        Bytes b{0xFF, 0xD8, 0xFF, 0xFF, 0xFF, 0xD0};
        const auto app0 = jpegWithApp0(1, 72);
        b.insert(b.end(), app0.begin() + 2, app0.end());
        CHECK(probeJfifDpi(spanReader(b)) == Approx(72.0));
    }
    SECTION("segment length below 2") {
        const Bytes b{0xFF, 0xD8, 0xFF, 0xE1, 0x00, 0x01};
        CHECK_FALSE(probeJfifDpi(spanReader(b)).has_value());
    }
    SECTION("segment past EOF") {
        const Bytes b{0xFF, 0xD8, 0xFF, 0xE1, 0x7F, 0xFF, 0x00};
        CHECK_FALSE(probeJfifDpi(spanReader(b)).has_value());
    }
    SECTION("stops at SOS") {
        Bytes b{0xFF, 0xD8, 0xFF, 0xDA, 0x00, 0x02};
        const auto app0 = jpegWithApp0(1, 300);
        b.insert(b.end(), app0.begin() + 2, app0.end());
        CHECK_FALSE(probeJfifDpi(spanReader(b)).has_value());
    }
    SECTION("stops after kMaxJpegSegments") {
        Bytes b{0xFF, 0xD8};
        for (std::size_t i = 0; i < kMaxJpegSegments; ++i) {
            b.insert(b.end(), {0xFF, 0xFE, 0x00, 0x02});
        }
        const auto app0 = jpegWithApp0(1, 300);
        b.insert(b.end(), app0.begin() + 2, app0.end());
        CHECK_FALSE(probeJfifDpi(spanReader(b)).has_value());
    }
}

TEST_CASE("probes read real fixtures through a file descriptor", "[probe]") {
    const auto png = imageinfo::test::readBytes(imageinfo::test::fixture("scan-4032x3024.png"));
    const auto info = probePng(spanReader(png));
    REQUIRE(info.has_value());
    CHECK(info->dotsPerInch == Approx(299.9994));
    const auto jpeg = imageinfo::test::readBytes(imageinfo::test::fixture("photo-jfif-dpcm.jpg"));
    CHECK(probeJfifDpi(spanReader(jpeg)) == Approx(299.72));
}
