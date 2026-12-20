#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace imageinfo::icc {

inline constexpr std::uint32_t kMaxTags = 1024;

// The profile's human-readable description from its 'desc' tag: ICC v2
// textDescriptionType ('desc', ASCII) or ICC v4 multiLocalizedUnicodeType
// ('mluc', en-US preferred, otherwise the first record). Every offset is
// bounds-checked; malformed input yields nullopt, never a read past the end.
[[nodiscard]] std::optional<std::string> description(std::span<const std::uint8_t> profile);

} // namespace imageinfo::icc
