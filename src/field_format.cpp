#include "field_format.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <vector>

namespace imageinfo::format {

std::pair<std::uint32_t, std::uint32_t>
renderedDimensions(std::uint32_t storedWidth, std::uint32_t storedHeight, int exifOrientation) {
    if (exifOrientation >= 5 && exifOrientation <= 8) {
        return {storedHeight, storedWidth};
    }
    return {storedWidth, storedHeight};
}

std::string orientationName(std::uint32_t width, std::uint32_t height) {
    if (width > height) {
        return "Landscape";
    }
    if (height > width) {
        return "Portrait";
    }
    return "Square";
}

double megapixels(std::uint32_t width, std::uint32_t height) {
    const std::uint64_t pixels = std::uint64_t{width} * std::uint64_t{height};
    return static_cast<double>(pixels) / 1'000'000.0;
}

std::string megapixelsDisplay(double mp) { return std::format("{:.1f} MP", mp); }

std::string trimmedOneDecimal(double value) {
    std::string text = std::format("{:.1f}", value);
    if (text.ends_with(".0")) {
        text.resize(text.size() - 2);
    }
    return text;
}

bool validExposure(double seconds) {
    return std::isfinite(seconds) && seconds >= kMinExposureSeconds && seconds <= kMaxExposureSeconds;
}

std::string exposureDisplay(double seconds) {
    if (seconds < 0.4) { // camera convention: 1/3 s reads as a fraction, 0.5 s as a decimal
        // validExposure() bounds seconds >= 1e-7, so 1/seconds <= 1e7: no overflow.
        return std::format("1/{} s", std::llround(1.0 / seconds));
    }
    return trimmedOneDecimal(seconds) + " s";
}

bool validFNumber(double f) { return std::isfinite(f) && f >= kMinFNumber && f <= kMaxFNumber; }

std::string apertureDisplay(double f) { return "f/" + trimmedOneDecimal(f); }

bool validFocalLength(double mm) { return std::isfinite(mm) && mm > 0.0 && mm <= kMaxFocalLengthMm; }

std::string focalLengthDisplay(double mm) { return trimmedOneDecimal(mm) + " mm"; }

std::optional<std::int64_t> dpiFrom(double dotsPerInch) {
    if (!std::isfinite(dotsPerInch) || dotsPerInch < kMinDpi || dotsPerInch > kMaxDpi) {
        return std::nullopt;
    }
    return std::llround(dotsPerInch);
}

std::optional<double> exposureFromApex(double shutterSpeedValue) {
    if (!std::isfinite(shutterSpeedValue) || std::fabs(shutterSpeedValue) > 64.0) {
        return std::nullopt;
    }
    const double seconds = std::exp2(-shutterSpeedValue);
    return validExposure(seconds) ? std::optional(seconds) : std::nullopt;
}

std::optional<double> fNumberFromApex(double apertureValue) {
    if (!std::isfinite(apertureValue) || std::fabs(apertureValue) > 64.0) {
        return std::nullopt;
    }
    const double f = std::pow(std::sqrt(2.0), apertureValue);
    return validFNumber(f) ? std::optional(f) : std::nullopt;
}

namespace {

std::string_view trimView(std::string_view text) {
    constexpr std::string_view kTrim(" \t\r\n\0", 5);
    const auto first = text.find_first_not_of(kTrim);
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(kTrim);
    return text.substr(first, last - first + 1);
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

std::optional<int> digits(std::string_view text, std::size_t pos, std::size_t count) {
    int value = 0;
    for (std::size_t i = pos; i < pos + count; ++i) {
        if (!isDigit(text[i])) {
            return std::nullopt;
        }
        value = value * 10 + (text[i] - '0');
    }
    return value;
}

// Offset "+HH:MM" / "-HH:MM" in seconds east of UTC; nullopt when absent or malformed.
std::optional<int> parseOffsetSeconds(std::string_view raw) {
    const auto text = trimView(raw);
    if (text.size() != 6 || (text[0] != '+' && text[0] != '-') || text[3] != ':') {
        return std::nullopt;
    }
    const auto hours = digits(text, 1, 2);
    const auto minutes = digits(text, 4, 2);
    if (!hours || !minutes || *minutes > 59) {
        return std::nullopt;
    }
    const int total = *hours * 3600 + *minutes * 60;
    if (total > 14 * 3600) {
        return std::nullopt;
    }
    return text[0] == '-' ? -total : total;
}

double parseSubSeconds(std::string_view raw) {
    const auto text = trimView(raw);
    if (text.empty()) {
        return 0.0;
    }
    double fraction = 0.0;
    double scale = 0.1;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (!isDigit(text[i])) {
            return 0.0; // malformed: ignore sub-seconds, keep the date
        }
        if (i < 9) {
            fraction += scale * (text[i] - '0');
            scale /= 10.0;
        }
    }
    return fraction;
}

} // namespace

std::optional<double> parseExifDateTime(std::string_view dateTime, std::string_view subSeconds,
                                        std::string_view offset) {
    const auto text = trimView(dateTime);
    if (text.size() != 19 || text[4] != ':' || text[7] != ':' || text[10] != ' ' ||
        text[13] != ':' || text[16] != ':') {
        return std::nullopt;
    }
    const auto year = digits(text, 0, 4);
    const auto month = digits(text, 5, 2);
    const auto day = digits(text, 8, 2);
    const auto hour = digits(text, 11, 2);
    const auto minute = digits(text, 14, 2);
    auto second = digits(text, 17, 2);
    if (!year || !month || !day || !hour || !minute || !second) {
        return std::nullopt;
    }
    if (*year < kMinYear || *year > kMaxYear || *hour > 23 || *minute > 59 || *second > 60) {
        return std::nullopt;
    }
    if (*second == 60) {
        second = 59; // leap second: clamp
    }
    using namespace std::chrono;
    const year_month_day ymd{std::chrono::year{*year}, std::chrono::month{static_cast<unsigned>(*month)},
                             std::chrono::day{static_cast<unsigned>(*day)}};
    if (!ymd.ok()) {
        return std::nullopt;
    }
    const double fraction = parseSubSeconds(subSeconds);

    if (const auto offsetSeconds = parseOffsetSeconds(offset)) {
        const auto utc = sys_days{ymd} + hours{*hour} + minutes{*minute} + seconds{*second} -
                         seconds{*offsetSeconds};
        const auto unix = static_cast<double>(utc.time_since_epoch().count()) + fraction;
        return std::isfinite(unix) ? std::optional(unix) : std::nullopt;
    }

    // No offset: the camera's wall clock, read as local time.
    std::tm local{};
    local.tm_year = *year - 1900;
    local.tm_mon = *month - 1;
    local.tm_mday = *day;
    local.tm_hour = *hour;
    local.tm_min = *minute;
    local.tm_sec = *second;
    local.tm_isdst = -1;
    const std::tm requested = local;
    errno = 0;
    const std::time_t result = std::mktime(&local);
    if (result == static_cast<std::time_t>(-1)) {
        // -1 is also the valid instant 1969-12-31 23:59:59 UTC; it is an error
        // only if errno says so or -1 does not map back to the requested fields.
        std::tm check{};
        const std::time_t minusOne = -1;
        if (errno != 0 || localtime_r(&minusOne, &check) == nullptr ||
            check.tm_year != requested.tm_year || check.tm_mon != requested.tm_mon ||
            check.tm_mday != requested.tm_mday || check.tm_hour != requested.tm_hour ||
            check.tm_min != requested.tm_min || check.tm_sec != requested.tm_sec) {
            return std::nullopt;
        }
    }
    const double unix = static_cast<double>(result) + fraction;
    return std::isfinite(unix) ? std::optional(unix) : std::nullopt;
}

namespace {

// Decodes strict UTF-8 into code points; nullopt if the bytes are not valid UTF-8.
std::optional<std::vector<char32_t>> decodeUtf8(std::string_view raw) {
    std::vector<char32_t> out;
    out.reserve(raw.size());
    std::size_t i = 0;
    while (i < raw.size()) {
        const auto b0 = static_cast<unsigned char>(raw[i]);
        std::size_t extra = 0;
        char32_t cp = 0;
        char32_t minimum = 0;
        if (b0 < 0x80) {
            cp = b0;
        } else if ((b0 & 0xE0U) == 0xC0U) {
            extra = 1;
            cp = b0 & 0x1FU;
            minimum = 0x80;
        } else if ((b0 & 0xF0U) == 0xE0U) {
            extra = 2;
            cp = b0 & 0x0FU;
            minimum = 0x800;
        } else if ((b0 & 0xF8U) == 0xF0U) {
            extra = 3;
            cp = b0 & 0x07U;
            minimum = 0x10000;
        } else {
            return std::nullopt;
        }
        if (raw.size() - i <= extra) {
            return std::nullopt; // truncated sequence
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto b = static_cast<unsigned char>(raw[i + k]);
            if ((b & 0xC0U) != 0x80U) {
                return std::nullopt;
            }
            cp = (cp << 6U) | (b & 0x3FU);
        }
        if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return std::nullopt;
        }
        out.push_back(cp);
        i += extra + 1;
    }
    return out;
}

void appendUtf8(std::string &out, char32_t cp) {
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

} // namespace

std::optional<std::string> sanitizeText(std::string_view raw) {
    // EXIF ASCII strings are often NUL-padded: stop at the first NUL.
    if (const auto nul = raw.find('\0'); nul != std::string_view::npos) {
        raw = raw.substr(0, nul);
    }
    std::vector<char32_t> codePoints;
    if (auto utf8 = decodeUtf8(raw)) {
        codePoints = std::move(*utf8);
    } else {
        codePoints.reserve(raw.size());
        for (const char c : raw) {
            codePoints.push_back(static_cast<unsigned char>(c)); // Latin-1
        }
    }
    std::vector<char32_t> kept;
    kept.reserve(codePoints.size());
    for (const char32_t cp : codePoints) {
        if (cp == U'\t' || cp == U'\n' || cp == U'\r') {
            kept.push_back(U' ');
        } else if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) {
            continue; // C0 / DEL / C1 controls
        } else {
            kept.push_back(cp);
        }
    }
    std::size_t first = 0;
    while (first < kept.size() && kept[first] == U' ') {
        ++first;
    }
    std::size_t last = kept.size();
    while (last > first && kept[last - 1] == U' ') {
        --last;
    }
    if (first == last) {
        return std::nullopt;
    }
    std::string out;
    const std::size_t end = std::min(last, first + kMaxTextCodePoints);
    for (std::size_t i = first; i < end; ++i) {
        appendUtf8(out, kept[i]);
    }
    return out;
}

} // namespace imageinfo::format
