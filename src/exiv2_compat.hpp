#pragma once

// The only header that includes exiv2. It hides the 0.27 / 0.28 API split:
//   0.27: Image::AutoPtr (std::auto_ptr), Value::toLong(long), DataBuf* iccProfile(),
//         AnyError base, enableBMFF() needed to turn BMFF on.
//   0.28: Image::UniquePtr, Value::toInt64(size_t), const DataBuf& iccProfile(),
//         Error base, enableBMFF() [[deprecated]] (BMFF on by default).

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
#include <exiv2/exiv2.hpp>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace imageinfo::exiv2compat {

#if EXIV2_TEST_VERSION(0, 28, 0)
inline constexpr bool kIsExiv2_028 = true;
using ExivError = Exiv2::Error;
#else
inline constexpr bool kIsExiv2_028 = false;
using ExivError = Exiv2::AnyError;
#endif

// Opens an already-verified file through a FileIo (never a path string handed to
// ImageFactory::open(path), which would dispatch http:// / ssh:// remote IO).
// Returns nullptr when exiv2 does not recognise the format. May throw ExivError.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
// Both API versions hand back a std::unique_ptr: the 0.27 std::auto_ptr is
// converted here so it never reaches (and never warns in) calling code.
using ImagePtr = std::unique_ptr<Exiv2::Image>;
#if EXIV2_TEST_VERSION(0, 28, 0)
inline ImagePtr openImage(const std::string &path) {
    Exiv2::BasicIo::UniquePtr io = std::make_unique<Exiv2::FileIo>(path);
    return Exiv2::ImageFactory::open(std::move(io));
}
#else
inline ImagePtr openImage(const std::string &path) {
    Exiv2::BasicIo::AutoPtr io(new Exiv2::FileIo(path));
    return ImagePtr(Exiv2::ImageFactory::open(io).release());
}
#endif
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

// The image's ICC profile bytes; an empty span when absent (never dereferences
// an empty DataBuf on either API).
inline std::span<const std::uint8_t> iccBytes(Exiv2::Image &image) {
#if EXIV2_TEST_VERSION(0, 28, 0)
    const Exiv2::DataBuf &buf = image.iccProfile();
    if (buf.empty()) {
        return {};
    }
    return {reinterpret_cast<const std::uint8_t *>(buf.c_data()), buf.size()};
#else
    const Exiv2::DataBuf *buf = image.iccProfile();
    if (buf == nullptr || buf->pData_ == nullptr || buf->size_ <= 0) {
        return {};
    }
    return {reinterpret_cast<const std::uint8_t *>(buf->pData_), static_cast<std::size_t>(buf->size_)};
#endif
}

inline std::optional<std::uint32_t> positive(std::int64_t v) {
    if (v <= 0 || v > static_cast<std::int64_t>(UINT32_MAX)) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(v);
}

inline std::optional<std::uint32_t> pixelWidth(const Exiv2::Image &image) {
    return positive(static_cast<std::int64_t>(image.pixelWidth()));
}
inline std::optional<std::uint32_t> pixelHeight(const Exiv2::Image &image) {
    return positive(static_cast<std::int64_t>(image.pixelHeight()));
}

// Component `n` of a datum as a finite double: rationals require a non-zero
// denominator, integers are converted; any other type, a missing component,
// or a non-finite result -> nullopt.
std::optional<double> numberAt(const Exiv2::Exifdatum &datum, std::size_t n = 0);

// Component `n` of an integer-typed datum; nullopt when absent or not integral.
std::optional<std::int64_t> intAt(const Exiv2::Exifdatum &datum, std::size_t n = 0);

} // namespace imageinfo::exiv2compat
