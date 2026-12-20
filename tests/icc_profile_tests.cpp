#include "icc_profile.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

using imageinfo::icc::description;

namespace {

void put32(std::vector<std::uint8_t> &buf, std::size_t at, std::uint32_t v) {
    if (buf.size() < at + 4) {
        buf.resize(at + 4);
    }
    buf[at] = static_cast<std::uint8_t>(v >> 24U);
    buf[at + 1] = static_cast<std::uint8_t>(v >> 16U);
    buf[at + 2] = static_cast<std::uint8_t>(v >> 8U);
    buf[at + 3] = static_cast<std::uint8_t>(v);
}

void put16(std::vector<std::uint8_t> &buf, std::size_t at, std::uint16_t v) {
    if (buf.size() < at + 2) {
        buf.resize(at + 2);
    }
    buf[at] = static_cast<std::uint8_t>(v >> 8U);
    buf[at + 1] = static_cast<std::uint8_t>(v);
}

// A profile whose single tag is `desc` holding `tag` bytes.
std::vector<std::uint8_t> profileWith(const std::vector<std::uint8_t> &tag) {
    std::vector<std::uint8_t> p(128 + 4 + 12, 0);
    put32(p, 128, 1);                       // tag count
    put32(p, 132, 0x64657363);              // 'desc'
    put32(p, 136, static_cast<std::uint32_t>(p.size())); // offset
    put32(p, 140, static_cast<std::uint32_t>(tag.size()));
    p.insert(p.end(), tag.begin(), tag.end());
    put32(p, 0, static_cast<std::uint32_t>(p.size())); // declared size
    return p;
}

std::vector<std::uint8_t> v2Desc(const std::string &text) {
    std::vector<std::uint8_t> tag(12, 0);
    put32(tag, 0, 0x64657363);
    put32(tag, 8, static_cast<std::uint32_t>(text.size() + 1));
    tag.insert(tag.end(), text.begin(), text.end());
    tag.push_back(0);
    return tag;
}

struct MlucRecord {
    std::string language;
    std::string country;
    std::u16string text;
};

std::vector<std::uint8_t> v4Mluc(const std::vector<MlucRecord> &records) {
    std::vector<std::uint8_t> tag(16 + 12 * records.size(), 0);
    put32(tag, 0, 0x6D6C7563);
    put32(tag, 8, static_cast<std::uint32_t>(records.size()));
    put32(tag, 12, 12);
    for (std::size_t i = 0; i < records.size(); ++i) {
        const std::size_t base = 16 + 12 * i;
        put16(tag, base, static_cast<std::uint16_t>((records[i].language[0] << 8) | records[i].language[1]));
        put16(tag, base + 2, static_cast<std::uint16_t>((records[i].country[0] << 8) | records[i].country[1]));
        put32(tag, base + 4, static_cast<std::uint32_t>(records[i].text.size() * 2));
        put32(tag, base + 8, static_cast<std::uint32_t>(tag.size()));
        for (const char16_t c : records[i].text) {
            tag.push_back(static_cast<std::uint8_t>(c >> 8U));
            tag.push_back(static_cast<std::uint8_t>(c));
        }
    }
    return tag;
}

} // namespace

TEST_CASE("ICC v2 desc text description", "[icc]") {
    const auto p = profileWith(v2Desc("Display P3"));
    CHECK(description(p) == "Display P3");
}

TEST_CASE("ICC v4 mluc prefers en-US, else the first record", "[icc]") {
    CHECK(description(profileWith(v4Mluc({{"fr", "FR", u"Profil"}, {"en", "US", u"sRGB IEC61966-2.1"}}))) ==
          "sRGB IEC61966-2.1");
    CHECK(description(profileWith(v4Mluc({{"de", "DE", u"Farbprofil ä"}}))) ==
          "Farbprofil \xC3\xA4");
    CHECK(description(profileWith(v4Mluc({{"en", "US", u"Emoji \U0001F600"}}))) ==
          "Emoji \xF0\x9F\x98\x80");
}

TEST_CASE("ICC malformed inputs resolve to nullopt", "[icc]") {
    const auto good = profileWith(v2Desc("Good"));

    CHECK_FALSE(description({}).has_value());
    CHECK_FALSE(description(std::vector<std::uint8_t>(131, 0)).has_value());

    auto declaredTooBig = good;
    put32(declaredTooBig, 0, static_cast<std::uint32_t>(good.size() + 100));
    CHECK_FALSE(description(declaredTooBig).has_value());

    auto hugeCount = good;
    put32(hugeCount, 128, 0xFFFFFFFFU);
    CHECK_FALSE(description(hugeCount).has_value());

    auto offsetOverflow = good;
    put32(offsetOverflow, 136, 0xFFFFFFF0U);
    CHECK_FALSE(description(offsetOverflow).has_value());

    auto sizePastEnd = good;
    put32(sizePastEnd, 140, 0x7FFFFFFFU);
    CHECK_FALSE(description(sizePastEnd).has_value());

    auto countPastTag = profileWith(v2Desc("Hi"));
    put32(countPastTag, 144 + 8, 0x10000);
    CHECK_FALSE(description(countPastTag).has_value());

    auto mluc = v4Mluc({{"en", "US", u"Text"}});
    put32(mluc, 16 + 8, 0xFFFF); // record offset past the tag
    CHECK_FALSE(description(profileWith(mluc)).has_value());

    auto oddLength = v4Mluc({{"en", "US", u"Text"}});
    put32(oddLength, 16 + 4, 7);
    CHECK_FALSE(description(profileWith(oddLength)).has_value());

    auto manyRecords = v4Mluc({{"en", "US", u"Text"}});
    put32(manyRecords, 8, 0x00FFFFFF);
    CHECK_FALSE(description(profileWith(manyRecords)).has_value());

    auto loneSurrogate = profileWith(v4Mluc({{"en", "US", std::u16string(1, char16_t{0xD800})}}));
    CHECK_FALSE(description(loneSurrogate).has_value());
}

TEST_CASE("ICC profile without a desc tag has no description", "[icc]") {
    auto p = profileWith(v2Desc("x"));
    put32(p, 132, 0x77747074); // 'wtpt'
    CHECK_FALSE(description(p).has_value());
}
