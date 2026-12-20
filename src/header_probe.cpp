#include "header_probe.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <limits>
#include <string_view>

#include <sys/types.h>
#include <unistd.h>

namespace imageinfo::probe {
namespace {

std::uint32_t be32(const std::uint8_t *p) {
    return (std::uint32_t{p[0]} << 24U) | (std::uint32_t{p[1]} << 16U) | (std::uint32_t{p[2]} << 8U) |
           std::uint32_t{p[3]};
}

std::uint16_t be16(const std::uint8_t *p) { return static_cast<std::uint16_t>((p[0] << 8U) | p[1]); }

bool readExact(const ReadAt &read, std::uint64_t offset, std::span<std::uint8_t> out) {
    return read(offset, out) == out.size();
}

} // namespace

ReadAt fdReader(int fd) {
    return [fd](std::uint64_t offset, std::span<std::uint8_t> out) -> std::size_t {
        if (offset > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
            return 0;
        }
        std::size_t done = 0;
        while (done < out.size()) {
            const ssize_t n = ::pread(fd, out.data() + done, out.size() - done,
                                      static_cast<off_t>(offset + done));
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                break;
            }
            done += static_cast<std::size_t>(n);
        }
        return done;
    };
}

ReadAt spanReader(std::span<const std::uint8_t> bytes) {
    return [bytes](std::uint64_t offset, std::span<std::uint8_t> out) -> std::size_t {
        if (offset >= bytes.size()) {
            return 0;
        }
        const auto start = static_cast<std::size_t>(offset);
        const std::size_t count = std::min(out.size(), bytes.size() - start);
        std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(start), count, out.begin());
        return count;
    };
}

std::optional<PngInfo> probePng(const ReadAt &read) {
    static constexpr std::array<std::uint8_t, 8> kSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::array<std::uint8_t, 8> signature{};
    if (!readExact(read, 0, signature) || signature != kSignature) {
        return std::nullopt;
    }
    PngInfo info;
    std::uint64_t offset = 8;
    for (std::size_t chunk = 0; chunk < kMaxPngChunks && offset < kMaxPngWalkBytes; ++chunk) {
        std::array<std::uint8_t, 8> header{};
        if (!readExact(read, offset, header)) {
            break; // truncated: keep what we found
        }
        const std::uint32_t length = be32(header.data());
        if (length > 0x7FFFFFFFU) {
            break; // invalid per the PNG spec
        }
        const auto type = std::string_view(reinterpret_cast<const char *>(header.data() + 4), 4);
        if (type == "IDAT" || type == "IEND") {
            break; // pHYs and sRGB must precede the image data
        }
        if (type == "pHYs" && length == 9) {
            std::array<std::uint8_t, 9> phys{};
            if (readExact(read, offset + 8, phys) && phys[8] == 1) {
                const std::uint32_t perMetreX = be32(phys.data());
                if (perMetreX > 0) {
                    info.dotsPerInch = static_cast<double>(perMetreX) * 0.0254;
                }
            }
        } else if (type == "sRGB") {
            info.srgbChunk = true;
        }
        offset += 12 + std::uint64_t{length}; // length + type + data + CRC
    }
    return info;
}

std::optional<double> probeJfifDpi(const ReadAt &read) {
    std::array<std::uint8_t, 2> soi{};
    if (!readExact(read, 0, soi) || soi[0] != 0xFF || soi[1] != 0xD8) {
        return std::nullopt;
    }
    std::uint64_t pos = 2;
    for (std::size_t segment = 0; segment < kMaxJpegSegments && pos < kMaxJpegWalkBytes; ++segment) {
        std::array<std::uint8_t, 1> byte{};
        if (!readExact(read, pos, byte) || byte[0] != 0xFF) {
            return std::nullopt; // not at a marker: malformed
        }
        // Skip fill bytes (a run of 0xFF) up to the marker code.
        std::uint8_t marker = 0xFF;
        while (marker == 0xFF) {
            ++pos;
            if (pos >= kMaxJpegWalkBytes || !readExact(read, pos, byte)) {
                return std::nullopt;
            }
            marker = byte[0];
        }
        ++pos; // past the marker code
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
            continue; // TEM / RSTn carry no length
        }
        if (marker == 0xDA || marker == 0xD9 || marker == 0x00) {
            return std::nullopt; // SOS / EOI reached (or stuffed byte): no JFIF density
        }
        std::array<std::uint8_t, 2> lengthBytes{};
        if (!readExact(read, pos, lengthBytes)) {
            return std::nullopt;
        }
        const std::uint16_t length = be16(lengthBytes.data());
        if (length < 2) {
            return std::nullopt;
        }
        if (marker == 0xE0 && length >= 2 + 14) {
            std::array<std::uint8_t, 14> app0{};
            if (!readExact(read, pos + 2, app0)) {
                return std::nullopt;
            }
            static constexpr std::array<std::uint8_t, 5> kJfif{'J', 'F', 'I', 'F', '\0'};
            if (std::equal(kJfif.begin(), kJfif.end(), app0.begin())) {
                const std::uint8_t units = app0[7];
                const std::uint16_t densityX = be16(app0.data() + 8);
                if (densityX == 0) {
                    return std::nullopt;
                }
                if (units == 1) {
                    return static_cast<double>(densityX);
                }
                if (units == 2) {
                    return static_cast<double>(densityX) * 2.54;
                }
                return std::nullopt; // units 0: aspect ratio only
            }
        }
        pos += length; // the length counts its own two bytes
    }
    return std::nullopt;
}

} // namespace imageinfo::probe
