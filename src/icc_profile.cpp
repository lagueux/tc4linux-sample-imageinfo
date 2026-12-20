#include "icc_profile.hpp"

#include "field_format.hpp"

#include <string_view>

namespace imageinfo::icc {
namespace {

constexpr std::size_t kHeaderBytes = 128;
constexpr std::size_t kTagEntryBytes = 12;
constexpr std::uint32_t kDescSignature = 0x64657363; // 'desc'
constexpr std::uint32_t kMlucSignature = 0x6D6C7563; // 'mluc'

// True when [offset, offset + length) lies inside a buffer of `size` bytes.
bool inBounds(std::size_t size, std::size_t offset, std::size_t length) {
    return offset <= size && length <= size - offset;
}

std::optional<std::uint32_t> be32(std::span<const std::uint8_t> data, std::size_t offset) {
    if (!inBounds(data.size(), offset, 4)) {
        return std::nullopt;
    }
    return (std::uint32_t{data[offset]} << 24U) | (std::uint32_t{data[offset + 1]} << 16U) |
           (std::uint32_t{data[offset + 2]} << 8U) | std::uint32_t{data[offset + 3]};
}

std::optional<std::uint16_t> be16(std::span<const std::uint8_t> data, std::size_t offset) {
    if (!inBounds(data.size(), offset, 2)) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>((data[offset] << 8U) | data[offset + 1]);
}

std::optional<std::string> textDescription(std::span<const std::uint8_t> tag) {
    const auto count = be32(tag, 8);
    if (!count || *count == 0 || !inBounds(tag.size(), 12, *count)) {
        return std::nullopt;
    }
    const auto *chars = reinterpret_cast<const char *>(tag.data() + 12);
    return format::sanitizeText(std::string_view(chars, *count));
}

std::optional<std::string> utf16beToUtf8(std::span<const std::uint8_t> bytes) {
    if (bytes.size() % 2 != 0) {
        return std::nullopt;
    }
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 2) {
        char32_t cp = static_cast<char32_t>((bytes[i] << 8U) | bytes[i + 1]);
        if (cp >= 0xD800 && cp <= 0xDBFF) { // high surrogate: needs a low one
            if (i + 3 >= bytes.size()) {
                return std::nullopt;
            }
            const auto low = static_cast<char32_t>((bytes[i + 2] << 8U) | bytes[i + 3]);
            if (low < 0xDC00 || low > 0xDFFF) {
                return std::nullopt;
            }
            cp = 0x10000 + ((cp - 0xD800) << 10U) + (low - 0xDC00);
            i += 2;
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return std::nullopt;
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        }
    }
    return out;
}

std::optional<std::string> multiLocalized(std::span<const std::uint8_t> tag) {
    const auto records = be32(tag, 8);
    const auto recordSize = be32(tag, 12);
    if (!records || !recordSize || *records == 0 || *records > kMaxTags || *recordSize < 12) {
        return std::nullopt;
    }
    std::optional<std::size_t> chosen;
    for (std::uint32_t r = 0; r < *records; ++r) {
        const std::size_t base = 16 + std::size_t{r} * *recordSize;
        const auto language = be16(tag, base);
        const auto country = be16(tag, base + 2);
        if (!language || !country || !inBounds(tag.size(), base, 12)) {
            return std::nullopt;
        }
        if (!chosen) {
            chosen = base;
        }
        if (*language == 0x656E && *country == 0x5553) { // "en" "US"
            chosen = base;
            break;
        }
    }
    const auto length = be32(tag, *chosen + 4);
    const auto offset = be32(tag, *chosen + 8);
    if (!length || !offset || !inBounds(tag.size(), *offset, *length)) {
        return std::nullopt;
    }
    const auto text = utf16beToUtf8(tag.subspan(*offset, *length));
    return text ? format::sanitizeText(*text) : std::nullopt;
}

} // namespace

std::optional<std::string> description(std::span<const std::uint8_t> profile) {
    if (profile.size() < kHeaderBytes + 4) {
        return std::nullopt;
    }
    // The declared size must not exceed what we hold.
    const auto declared = be32(profile, 0);
    if (!declared || *declared < kHeaderBytes + 4 || *declared > profile.size()) {
        return std::nullopt;
    }
    const auto data = profile.first(*declared);
    const auto tagCount = be32(data, kHeaderBytes);
    if (!tagCount || *tagCount > kMaxTags ||
        !inBounds(data.size(), kHeaderBytes + 4, std::size_t{*tagCount} * kTagEntryBytes)) {
        return std::nullopt;
    }
    for (std::uint32_t t = 0; t < *tagCount; ++t) {
        const std::size_t entry = kHeaderBytes + 4 + std::size_t{t} * kTagEntryBytes;
        const auto signature = be32(data, entry);
        const auto offset = be32(data, entry + 4);
        const auto size = be32(data, entry + 8);
        if (!signature || !offset || !size || *signature != kDescSignature) {
            continue;
        }
        if (*size < 12 || !inBounds(data.size(), *offset, *size)) {
            return std::nullopt;
        }
        const auto tag = data.subspan(*offset, *size);
        const auto type = be32(tag, 0);
        if (type == kDescSignature) {
            return textDescription(tag);
        }
        if (type == kMlucSignature) {
            return multiLocalized(tag);
        }
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace imageinfo::icc
