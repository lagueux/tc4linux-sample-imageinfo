// Adversarial verification tests covering namespace collision-freedom,
// all 12 field semantics & boundary inputs, hostile/non-image inputs over
// the live wire, cache invalidation, single-flight cancellation, and
// mixed valid+corrupt XMP/EXIF/PNG concurrency.

#include "exiv2_compat.hpp"
#include "exiv2_reader.hpp"
#include "exiv2_reader_detail.hpp"
#include "exiv2_runtime.hpp"
#include "field_format.hpp"
#include "field_ids.hpp"
#include "header_probe.hpp"
#include "icc_profile.hpp"
#include "image_info_content_provider.hpp"
#include "image_properties_provider.hpp"
#include "record_cache.hpp"
#include "test_support.hpp"

#include <tc4/pluginsdk/payloads.hpp>
#include <tc4/pluginsdk/wire.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <latch>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ; // NOLINT(readability-redundant-declaration)

using namespace imageinfo;
using namespace tc4::pluginsdk;
using namespace std::chrono_literals;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

fs::path bundleDir() { return fs::path(TC4_IMAGEINFO_BUNDLE_DIR); }

class WireClient {
  public:
    WireClient() {
        static_cast<void>(std::signal(SIGPIPE, SIG_IGN));
        if (::pipe2(toChild_, O_CLOEXEC) != 0 || ::pipe2(fromChild_, O_CLOEXEC) != 0) {
            throw std::runtime_error("pipe2 failed");
        }
        posix_spawn_file_actions_t actions{};
        ::posix_spawn_file_actions_init(&actions);
        ::posix_spawn_file_actions_adddup2(&actions, toChild_[0], STDIN_FILENO);
        ::posix_spawn_file_actions_adddup2(&actions, fromChild_[1], STDOUT_FILENO);
        const std::string exe = (bundleDir() / "Contents/Linux/ImageInfo").string();
        std::string arg0 = exe;
        char *argv[] = {arg0.data(), nullptr};
        const int rc = ::posix_spawn(&pid_, exe.c_str(), &actions, nullptr, argv, environ);
        ::posix_spawn_file_actions_destroy(&actions);
        if (rc != 0) {
            throw std::runtime_error("posix_spawn failed: " + exe);
        }
        closeFd(toChild_[0]);
        closeFd(fromChild_[1]);
    }
    ~WireClient() {
        closeFd(toChild_[1]);
        if (pid_ > 0) {
            static_cast<void>(waitExit(std::chrono::seconds(5)));
            if (pid_ > 0) {
                ::kill(pid_, SIGKILL);
                ::waitpid(pid_, nullptr, 0);
            }
        }
        closeFd(fromChild_[0]);
    }
    WireClient(const WireClient &) = delete;
    WireClient &operator=(const WireClient &) = delete;
    WireClient(WireClient &&) = delete;
    WireClient &operator=(WireClient &&) = delete;

    void send(int id, const std::string &method, const QByteArray &payload = {}) {
        const QByteArray frame = checkedFrame(encode(Request{.id = id, .method = method, .payload = payload}));
        std::size_t done = 0;
        while (done < static_cast<std::size_t>(frame.size())) {
            const ssize_t n = ::write(toChild_[1], frame.constData() + done,
                                      static_cast<std::size_t>(frame.size()) - done);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                throw std::runtime_error("write failed");
            }
            done += static_cast<std::size_t>(n);
        }
    }

    std::optional<Response> read(std::chrono::milliseconds timeout = std::chrono::seconds(10)) {
        QByteArray header;
        if (!readExact(header, kFrameHeaderBytes, timeout)) {
            return std::nullopt;
        }
        QByteArray body;
        if (!readExact(body, frameLength(header), timeout)) {
            return std::nullopt;
        }
        auto response = decodeResponse(body);
        if (!response) {
            throw std::runtime_error("stdout carried a non-frame");
        }
        return response;
    }

    void hello() {
        send(1, method::hello,
             encodePayload(HostHello{.hostVersion = "1.0.0",
                                     .minimumSDKVersion = kMinimumSdkVersion,
                                     .sdkVersion = kSdkVersion,
                                     .services = hostsvc::singleReplyKeepAlive | hostsvc::requestCancellation}));
        const auto r = read();
        REQUIRE(r.has_value());
        REQUIRE_FALSE(r->error.has_value());
        REQUIRE(r->payload.has_value());
        const auto h = decodePayload<Hello>(*r->payload);
        REQUIRE(h.has_value());
        CHECK(h->id == "com.tc4linux.sample.imageinfo");
    }

    std::optional<FieldValue> queryPath(int id, const std::string &field, const fs::path &path) {
        send(id, method::contentValue, encodePayload(FieldRequest{.field = field, .path = path.string()}));
        const auto r = read();
        REQUIRE(r.has_value());
        REQUIRE(r->id == id);
        REQUIRE_FALSE(r->error.has_value());
        REQUIRE(r->isFinal);
        if (!r->payload) {
            return std::nullopt;
        }
        const auto dto = decodePayload<FieldValueDTO>(*r->payload);
        REQUIRE(dto.has_value());
        return dto->value;
    }

    void closeInput() { closeFd(toChild_[1]); }

    std::optional<int> waitExit(std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            int status = 0;
            const pid_t r = ::waitpid(pid_, &status, WNOHANG);
            if (r == pid_) {
                pid_ = -1;
                return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            }
            ::usleep(10'000);
        }
        return std::nullopt;
    }

  private:
    static void closeFd(int &fd) {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    bool readExact(QByteArray &buf, std::size_t count, std::chrono::milliseconds timeout) {
        buf.resize(static_cast<qsizetype>(count));
        std::size_t got = 0;
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (got < count) {
            const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0) {
                return false;
            }
            pollfd pfd{.fd = fromChild_[0], .events = POLLIN, .revents = 0};
            const int ready = ::poll(&pfd, 1, static_cast<int>(left.count()));
            if (ready < 0 && errno == EINTR) {
                continue;
            }
            if (ready <= 0) {
                return false;
            }
            const ssize_t n = ::read(fromChild_[0], buf.data() + got, count - got);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return false;
            }
            got += static_cast<std::size_t>(n);
        }
        return true;
    }

    pid_t pid_ = -1;
    int toChild_[2] = {-1, -1};
    int fromChild_[2] = {-1, -1};
};

using Bytes = std::vector<std::uint8_t>;

void put32(Bytes &buf, std::size_t at, std::uint32_t v) {
    if (buf.size() < at + 4) {
        buf.resize(at + 4);
    }
    buf[at] = static_cast<std::uint8_t>(v >> 24U);
    buf[at + 1] = static_cast<std::uint8_t>(v >> 16U);
    buf[at + 2] = static_cast<std::uint8_t>(v >> 8U);
    buf[at + 3] = static_cast<std::uint8_t>(v);
}

void append32(Bytes &b, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        b.push_back(static_cast<std::uint8_t>(v >> static_cast<unsigned>(shift)));
    }
}

void appendPngChunk(Bytes &b, std::string_view type, const Bytes &data) {
    append32(b, static_cast<std::uint32_t>(data.size()));
    b.insert(b.end(), type.begin(), type.end());
    b.insert(b.end(), data.begin(), data.end());
    append32(b, 0);
}

class Gate {
  public:
    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        cv_.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [&] { return open_; });
    }

  private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool open_ = false;
};

} // namespace

// ---------------------------------------------------------------------------
// Area 1: Namespace collision-freedom (live wire)
// ---------------------------------------------------------------------------

TEST_CASE("adversarial wire: content.fields has 12 unique imageinfo.* IDs and zero img.* IDs",
          "[adversarial][wire][namespace]") {
    WireClient plugin;
    plugin.hello();

    plugin.send(2, method::contentFields);
    const auto reply = plugin.read();
    REQUIRE(reply.has_value());
    REQUIRE_FALSE(reply->error.has_value());
    REQUIRE(reply->payload.has_value());
    const auto fields = decodePayload<Fields>(*reply->payload);
    REQUIRE(fields.has_value());
    REQUIRE(fields->fields.size() == 12);

    std::set<std::string> seenIds;
    for (const auto &f : fields->fields) {
        CHECK(f.id.starts_with("imageinfo."));
        CHECK_FALSE(f.id.starts_with("img."));
        CHECK_FALSE(f.id.starts_with("fs."));
        CHECK_FALSE(f.id.starts_with("fileinfo."));
        CHECK(seenIds.insert(f.id).second);
    }
    CHECK(seenIds.size() == 12);

    // Built-in img.* IDs, unknown imageinfo.* IDs, and empty ID all return blank (never wire error).
    const auto photo = test::fixture("photo-orient6.jpg");
    int reqId = 10;
    for (const char *unknown : {"img.width", "img.height", "img.dpi", "img.colorProfile", "img.orientation",
                                "imageinfo.doesNotExist", ""}) {
        INFO("field=" << unknown);
        CHECK_FALSE(plugin.queryPath(reqId++, unknown, photo).has_value());
    }

    plugin.closeInput();
    CHECK(plugin.waitExit(std::chrono::seconds(5)) == 0);
}

// ---------------------------------------------------------------------------
// Area 2: All 12 field semantics & boundary inputs
// ---------------------------------------------------------------------------

TEST_CASE("adversarial: DPI EXIF inch/cm, omitted unit, invalid rationals, and PNG pHYs edge cases",
          "[adversarial][dpi]") {
    ensureExiv2Runtime();

    // Omitted ResolutionUnit defaults to inches (2).
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::URational(200, 1);
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK(rec.dpi == 200);
    }
    // Inch unit explicit.
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::URational(72, 1);
        exif["Exif.Image.ResolutionUnit"] = std::uint16_t{2};
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK(rec.dpi == 72);
    }
    // Centimetre conversion (118.11 dpcm -> 300 dpi).
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::URational(11811, 100);
        exif["Exif.Image.ResolutionUnit"] = std::uint16_t{3};
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK(rec.dpi == 300);
    }
    // Zero denominator, zero numerator, negative numerator, negative denominator, unknown unit -> blank.
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::URational(300, 0);
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.dpi.has_value());
    }
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::URational(0, 1);
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.dpi.has_value());
    }
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::Rational(-300, 1);
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.dpi.has_value());
    }
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::Rational(300, -1);
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.dpi.has_value());
    }
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.XResolution"] = Exiv2::URational(300, 1);
        exif["Exif.Image.ResolutionUnit"] = std::uint16_t{99};
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.dpi.has_value());
    }

    // PNG pHYs with perMetreX == 0 or malformed length -> blank; 3780 ppm -> 96 dpi.
    {
        Bytes png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        Bytes physZero;
        append32(physZero, 0);
        append32(physZero, 3780);
        physZero.push_back(1);
        appendPngChunk(png, "pHYs", physZero);
        const auto info = probe::probePng(probe::spanReader(png));
        REQUIRE(info.has_value());
        CHECK_FALSE(info->dotsPerInch.has_value());
    }
    {
        Bytes png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        appendPngChunk(png, "pHYs", Bytes(8, 1)); // wrong length (must be 9)
        const auto info = probe::probePng(probe::spanReader(png));
        REQUIRE(info.has_value());
        CHECK_FALSE(info->dotsPerInch.has_value());
    }
    {
        Bytes png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        Bytes phys96;
        append32(phys96, 3780);
        append32(phys96, 3780);
        phys96.push_back(1);
        appendPngChunk(png, "pHYs", phys96);
        const auto info = probe::probePng(probe::spanReader(png));
        REQUIRE(info.has_value());
        REQUIRE(info->dotsPerInch.has_value());
        CHECK(format::dpiFrom(*info->dotsPerInch) == 96);
    }
}

TEST_CASE("adversarial: ICC colorProfile malformed inputs and EXIF ColorSpace fallback", "[adversarial][icc]") {
    ensureExiv2Runtime();

    // Helper building a single-tag ICC profile.
    auto makeProfile = [](std::uint32_t tagSig, const Bytes &tagBytes) {
        Bytes p(128 + 4 + 12, 0);
        put32(p, 128, 1);
        put32(p, 132, tagSig);
        put32(p, 136, static_cast<std::uint32_t>(p.size()));
        put32(p, 140, static_cast<std::uint32_t>(tagBytes.size()));
        p.insert(p.end(), tagBytes.begin(), tagBytes.end());
        put32(p, 0, static_cast<std::uint32_t>(p.size()));
        return p;
    };

    // Truncated profile header.
    CHECK_FALSE(icc::description(Bytes(64, 0)).has_value());

    // v2 desc with zero count -> blank.
    Bytes zeroCount(12, 0);
    put32(zeroCount, 0, 0x64657363);
    put32(zeroCount, 8, 0);
    CHECK_FALSE(icc::description(makeProfile(0x64657363, zeroCount)).has_value());

    // v2 desc with whitespace-only string -> blank.
    Bytes spaces(12, 0);
    put32(spaces, 0, 0x64657363);
    put32(spaces, 8, 4);
    spaces.insert(spaces.end(), {' ', ' ', ' ', 0});
    CHECK_FALSE(icc::description(makeProfile(0x64657363, spaces)).has_value());

    // Unsupported tag type inside 'desc' entry -> blank.
    Bytes bogusType(16, 0);
    put32(bogusType, 0, 0x78787878);
    CHECK_FALSE(icc::description(makeProfile(0x64657363, bogusType)).has_value());

    // EXIF ColorSpace=1 sets sRGB fallback; ColorSpace=65535 (uncalibrated) does not.
    Exiv2::ExifData srgbExif;
    srgbExif["Exif.Photo.ColorSpace"] = std::uint16_t{1};
    ImageRecord rec1;
    CHECK(detail::fillFromExif(srgbExif, rec1).colorSpaceSrgb);

    Exiv2::ExifData uncalExif;
    uncalExif["Exif.Photo.ColorSpace"] = std::uint16_t{65535};
    ImageRecord rec2;
    CHECK_FALSE(detail::fillFromExif(uncalExif, rec2).colorSpaceSrgb);
}

TEST_CASE("adversarial: cameraMake, cameraModel, lens UTF-8 trimming and placeholder filtering",
          "[adversarial][text]") {
    ensureExiv2Runtime();

    // Trimmed UTF-8 strings.
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.Make"] = "  Fujifilm  ";
        exif["Exif.Image.Model"] = "  X-T5 Caf\xC3\xA9  ";
        exif["Exif.Photo.LensModel"] = "  XF 35mm f/1.4 R  ";
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK(rec.cameraMake == "Fujifilm");
        CHECK(rec.cameraModel == "X-T5 Caf\xC3\xA9");
        CHECK(rec.lens == "XF 35mm f/1.4 R");
    }

    // Empty, whitespace, and control-only camera strings -> blank.
    {
        Exiv2::ExifData exif;
        exif["Exif.Image.Make"] = "   \t\r\n  ";
        exif["Exif.Image.Model"] = "\x01\x02\x7F";
        exif["Exif.Photo.LensModel"] = "   ";
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.cameraMake.has_value());
        CHECK_FALSE(rec.cameraModel.has_value());
        CHECK_FALSE(rec.lens.has_value());
    }

    // Non-plausible lens placeholders -> blank.
    for (const char *bogusLens : {"0", "----", "Unknown", "(65535)", "50.0", "24 - 70"}) {
        INFO("lens=" << bogusLens);
        Exiv2::ExifData exif;
        exif["Exif.Photo.LensModel"] = bogusLens;
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.lens.has_value());
    }
}

TEST_CASE("adversarial: dateTaken 1900..2260, pre-1970 negative unix, offsets, and invalid dates",
          "[adversarial][date]") {
    ensureExiv2Runtime();

    // Offsets: +00:00, -00:00, +14:00, -14:00.
    CHECK(format::parseExifDateTime("2024:05:17 12:30:05", "", "+00:00") == Approx(1715949005.0));
    CHECK(format::parseExifDateTime("2024:05:17 12:30:05", "", "-00:00") == Approx(1715949005.0));
    CHECK(format::parseExifDateTime("2024:05:17 14:00:00", "", "+14:00") == Approx(1715904000.0));
    CHECK(format::parseExifDateTime("2024:05:17 00:00:00", "", "-14:00") == Approx(1715954400.0));

    // Pre-1970 negative Unix timestamp via EXIF -> shape().
    {
        Exiv2::ExifData exif;
        exif["Exif.Photo.DateTimeOriginal"] = "1965:07:20 12:34:56";
        exif["Exif.Photo.OffsetTimeOriginal"] = "+00:00";
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        const auto shaped = ImagePropertiesProvider::shape("imageinfo.dateTaken", rec);
        REQUIRE(shaped.has_value());
        REQUIRE(std::holds_alternative<Date>(*shaped));
        CHECK(std::get<Date>(*shaped).unixSeconds < 0.0);
        CHECK(std::get<Date>(*shaped).unixSeconds == Approx(-140441104.0));
    }

    // Boundary years 1900 and 2260 succeed through shape().
    for (const char *validDate : {"1900:01:01 00:00:00", "2260:12:31 23:59:59"}) {
        INFO("date=" << validDate);
        Exiv2::ExifData exif;
        exif["Exif.Photo.DateTimeOriginal"] = validDate;
        exif["Exif.Photo.OffsetTimeOriginal"] = "+00:00";
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        const auto shaped = ImagePropertiesProvider::shape("imageinfo.dateTaken", rec);
        REQUIRE(shaped.has_value());
        REQUIRE(std::holds_alternative<Date>(*shaped));
        CHECK(std::isfinite(std::get<Date>(*shaped).unixSeconds));
    }

    // Out-of-range years and invalid calendar dates -> blank through shape().
    for (const char *badDate : {"1899:12:31 23:59:59", "2261:01:01 00:00:00", "0000:00:00 00:00:00",
                                "2025:02:30 12:00:00", "2025:04:31 12:00:00", "2025:02:29 12:00:00"}) {
        INFO("badDate=" << badDate);
        Exiv2::ExifData exif;
        exif["Exif.Photo.DateTimeOriginal"] = badDate;
        exif["Exif.Photo.OffsetTimeOriginal"] = "+00:00";
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(ImagePropertiesProvider::shape("imageinfo.dateTaken", rec).has_value());
    }
}

TEST_CASE("adversarial: exposure, aperture, ISO, focalLength boundaries and sort projection",
          "[adversarial][exif]") {
    ensureExiv2Runtime();

    // Exposure: negative signed rational, zero denom, out-of-range -> blank; APEX fallback works.
    {
        Exiv2::ExifData exif;
        exif["Exif.Photo.ExposureTime"] = Exiv2::Rational(-1, 250);
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        CHECK_FALSE(rec.exposureSeconds.has_value());
    }
    {
        Exiv2::ExifData exif;
        exif["Exif.Photo.ExposureTime"] = Exiv2::URational(1, 0);
        exif["Exif.Photo.ShutterSpeedValue"] = Exiv2::Rational(8, 1); // 2^-8 = 1/256 s
        ImageRecord rec;
        detail::fillFromExif(exif, rec);
        REQUIRE(rec.exposureSeconds.has_value());
        CHECK(*rec.exposureSeconds == Approx(1.0 / 256.0));
        const auto shaped = ImagePropertiesProvider::shape("imageinfo.exposureTime", rec);
        REQUIRE(shaped.has_value());
        CHECK(std::get<Decimal>(*shaped).display == "1/256 s");
    }
    // Numeric sort projection: 1/1000 s < 1/250 s < 0.5 s.
    {
        ImageRecord fast;
        fast.exposureSeconds = 0.001;
        ImageRecord med;
        med.exposureSeconds = 0.004;
        ImageRecord slow;
        slow.exposureSeconds = 0.5;
        const auto dFast = std::get<Decimal>(*ImagePropertiesProvider::shape("imageinfo.exposureTime", fast));
        const auto dMed = std::get<Decimal>(*ImagePropertiesProvider::shape("imageinfo.exposureTime", med));
        const auto dSlow = std::get<Decimal>(*ImagePropertiesProvider::shape("imageinfo.exposureTime", slow));
        CHECK(dFast.value < dMed.value);
        CHECK(dMed.value < dSlow.value);
        CHECK(dFast.display == "1/1000 s");
        CHECK(dMed.display == "1/250 s");
        CHECK(dSlow.display == "0.5 s");
    }

    // Aperture: zero-denom, negative, zero, out-of-range -> blank; APEX fallback & numeric sort.
    {
        for (const auto &bad : {Exiv2::Rational(28, 0), Exiv2::Rational(-28, 10), Exiv2::Rational(0, 1),
                                Exiv2::Rational(4, 10), Exiv2::Rational(300, 1)}) {
            Exiv2::ExifData exif;
            exif["Exif.Photo.FNumber"] = bad;
            ImageRecord rec;
            detail::fillFromExif(exif, rec);
            CHECK_FALSE(rec.fNumber.has_value());
        }
        Exiv2::ExifData apexExif;
        apexExif["Exif.Photo.FNumber"] = Exiv2::URational(0, 0);
        apexExif["Exif.Photo.ApertureValue"] = Exiv2::Rational(6, 1); // sqrt(2)^6 = 8.0
        ImageRecord rec;
        detail::fillFromExif(apexExif, rec);
        REQUIRE(rec.fNumber.has_value());
        CHECK(*rec.fNumber == Approx(8.0));
        const auto shaped = ImagePropertiesProvider::shape("imageinfo.aperture", rec);
        REQUIRE(shaped.has_value());
        CHECK(std::get<Decimal>(*shaped).display == "f/8");

        ImageRecord wide;
        wide.fNumber = 2.8;
        ImageRecord narrow;
        narrow.fNumber = 11.0;
        const auto dWide = std::get<Decimal>(*ImagePropertiesProvider::shape("imageinfo.aperture", wide));
        const auto dNarrow = std::get<Decimal>(*ImagePropertiesProvider::shape("imageinfo.aperture", narrow));
        CHECK(dWide.value < dNarrow.value);
        CHECK(dWide.display == "f/2.8");
        CHECK(dNarrow.display == "f/11");
    }

    // ISO: 0, negative, above max -> blank; 1 and 10'000'000 -> valid.
    {
        Exiv2::ExifData zeroIso;
        zeroIso["Exif.Photo.ISOSpeedRatings"] = std::uint16_t{0};
        ImageRecord rZero;
        detail::fillFromExif(zeroIso, rZero);
        CHECK_FALSE(rZero.iso.has_value());

        Exiv2::ExifData negIso;
        negIso["Exif.Photo.ISOSpeedRatings"] = std::int16_t{-100};
        ImageRecord rNeg;
        detail::fillFromExif(negIso, rNeg);
        CHECK_FALSE(rNeg.iso.has_value());

        Exiv2::ExifData hugeIso;
        hugeIso["Exif.Photo.ISOSpeed"] = std::uint32_t{10'000'001};
        ImageRecord rHuge;
        detail::fillFromExif(hugeIso, rHuge);
        CHECK_FALSE(rHuge.iso.has_value());

        Exiv2::ExifData minIso;
        minIso["Exif.Photo.ISOSpeedRatings"] = std::uint16_t{1};
        ImageRecord rMin;
        detail::fillFromExif(minIso, rMin);
        CHECK(rMin.iso == 1);
    }

    // Focal length: zero-denom, negative, zero, above max -> blank; numeric sort 24 < 100.
    {
        for (const auto &bad : {Exiv2::Rational(50, 0), Exiv2::Rational(-50, 1), Exiv2::Rational(0, 1),
                                Exiv2::Rational(10001, 1)}) {
            Exiv2::ExifData exif;
            exif["Exif.Photo.FocalLength"] = bad;
            ImageRecord rec;
            detail::fillFromExif(exif, rec);
            CHECK_FALSE(rec.focalLengthMm.has_value());
        }
        ImageRecord fl24;
        fl24.focalLengthMm = 24.0;
        ImageRecord fl100;
        fl100.focalLengthMm = 100.0;
        const auto d24 = std::get<Decimal>(*ImagePropertiesProvider::shape("imageinfo.focalLength", fl24));
        const auto d100 = std::get<Decimal>(*ImagePropertiesProvider::shape("imageinfo.focalLength", fl100));
        CHECK(d24.value < d100.value);
        CHECK(d24.display == "24 mm");
        CHECK(d100.display == "100 mm");
    }
}

TEST_CASE("adversarial: orientation EXIF tags 1-8 across landscape, portrait, square, and invalid tags",
          "[adversarial][orientation]") {
    auto orient = [](std::uint32_t w, std::uint32_t h, int tag) {
        ImageRecord rec;
        rec.storedWidth = w;
        rec.storedHeight = h;
        rec.exifOrientation = tag;
        const auto v = ImagePropertiesProvider::shape("imageinfo.orientation", rec);
        REQUIRE(v.has_value());
        return std::get<Text>(*v).value;
    };

    for (int tag = 1; tag <= 4; ++tag) {
        CHECK(orient(64, 48, tag) == "Landscape");
        CHECK(orient(48, 64, tag) == "Portrait");
        CHECK(orient(50, 50, tag) == "Square");
    }
    for (int tag = 5; tag <= 8; ++tag) {
        CHECK(orient(64, 48, tag) == "Portrait");
        CHECK(orient(48, 64, tag) == "Landscape");
        CHECK(orient(50, 50, tag) == "Square");
    }
    for (int invalid : {0, 9, -1, 99}) {
        CHECK(orient(64, 48, invalid) == "Landscape");
        CHECK(orient(48, 64, invalid) == "Portrait");
        CHECK(orient(50, 50, invalid) == "Square");
    }
}

TEST_CASE("adversarial: megapixels numeric sort beats lexicographic string sort (2.0 < 12.2)",
          "[adversarial][megapixels]") {
    ImageRecord smallImg;
    smallImg.storedWidth = 2000;
    smallImg.storedHeight = 1000;

    ImageRecord largeImg;
    largeImg.storedWidth = 4032;
    largeImg.storedHeight = 3024;

    const auto smallVal = ImagePropertiesProvider::shape("imageinfo.megapixels", smallImg);
    const auto largeVal = ImagePropertiesProvider::shape("imageinfo.megapixels", largeImg);
    REQUIRE(smallVal.has_value());
    REQUIRE(largeVal.has_value());
    const auto &smallDec = std::get<Decimal>(*smallVal);
    const auto &largeDec = std::get<Decimal>(*largeVal);

    CHECK(smallDec.value == Approx(2.0));
    CHECK(smallDec.display == "2.0 MP");
    CHECK(largeDec.value == Approx(12.192768));
    CHECK(largeDec.display == "12.2 MP");
    // Numeric sort puts 2.0 MP before 12.2 MP even though "12.2 MP" < "2.0 MP" as strings.
    CHECK(smallDec.value < largeDec.value);
    CHECK(largeDec.display < smallDec.display);
}

// ---------------------------------------------------------------------------
// Area 3: Hostile / non-image inputs (provider + live wire)
// ---------------------------------------------------------------------------

TEST_CASE("adversarial: 0-byte file and truncated PNG return blank across all 12 fields",
          "[adversarial][hostile]") {
    const test::TempDir dir;
    const auto emptyFile = dir.path() / "empty.jpg";
    {
        std::ofstream out(emptyFile, std::ios::binary);
        REQUIRE(out.good());
    }
    const auto truncPng = dir.path() / "truncated.png";
    {
        std::ofstream out(truncPng, std::ios::binary);
        const char bytes[] = {'\x89', 'P', 'N', 'G', '\r', '\n', '\x1A', '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
        out.write(bytes, sizeof(bytes));
        REQUIRE(out.good());
    }

    ImagePropertiesProvider provider;
    for (const auto &path : {emptyFile, truncPng}) {
        for (const auto &spec : kFieldSpecs) {
            INFO(path.filename() << " " << spec.id);
            CHECK_FALSE(provider.value(spec.id, path, {}).has_value());
        }
    }
}

TEST_CASE("adversarial wire: 0-byte file, directory, truncated PNG, and FIFO return blank without hanging",
          "[adversarial][wire][hostile]") {
    const test::TempDir dir;
    const auto emptyFile = dir.path() / "zero.jpg";
    {
        std::ofstream out(emptyFile, std::ios::binary);
        REQUIRE(out.good());
    }
    const auto subdir = dir.path() / "folder.jpg";
    REQUIRE(fs::create_directory(subdir));

    const auto truncPng = dir.path() / "broken.png";
    {
        std::ofstream out(truncPng, std::ios::binary);
        const char bytes[] = {'\x89', 'P', 'N', 'G', '\r', '\n', '\x1A', '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
        out.write(bytes, sizeof(bytes));
        REQUIRE(out.good());
    }

    const auto fifo = dir.path() / "pipe.jpg";
    REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);

    WireClient plugin;
    plugin.hello();

    CHECK_FALSE(plugin.queryPath(10, "imageinfo.dpi", emptyFile).has_value());
    CHECK_FALSE(plugin.queryPath(11, "imageinfo.orientation", subdir).has_value());
    CHECK_FALSE(plugin.queryPath(12, "imageinfo.megapixels", truncPng).has_value());

    const auto beforeFifo = std::chrono::steady_clock::now();
    CHECK_FALSE(plugin.queryPath(13, "imageinfo.dpi", fifo).has_value());
    CHECK(std::chrono::steady_clock::now() - beforeFifo < std::chrono::seconds(1));

    // Plugin remains healthy and serves a subsequent valid image cleanly.
    const auto iso = plugin.queryPath(14, "imageinfo.iso", test::fixture("photo-orient6.jpg"));
    REQUIRE(iso.has_value());
    CHECK(std::get<Number>(*iso).value == 400);

    plugin.closeInput();
    CHECK(plugin.waitExit(std::chrono::seconds(5)) == 0);
}

// ---------------------------------------------------------------------------
// Area 4: Cache mtime invalidation, multi-waiter single-flight, XMP+corrupt burst
// ---------------------------------------------------------------------------

TEST_CASE("adversarial: mtime-only change on same file size invalidates provider cache",
          "[adversarial][cache]") {
    const test::TempDir dir;
    const auto file = dir.path() / "photo.jpg";
    fs::copy_file(test::fixture("photo-orient6.jpg"), file);

    std::atomic<int> calls{0};
    const Loader counting = [&](int fd, std::stop_token stop) {
        ++calls;
        return ImagePropertiesProvider::defaultLoader()(fd, stop);
    };
    ImagePropertiesProvider provider(counting);

    const auto v1 = provider.value("imageinfo.iso", file, {});
    REQUIRE(v1.has_value());
    CHECK(std::get<Number>(*v1).value == 400);
    CHECK(calls == 1);

    // Second read hits cache.
    const auto v2 = provider.value("imageinfo.iso", file, {});
    REQUIRE(v2.has_value());
    CHECK(calls == 1);

    // Advance mtime without altering inode or file size.
    const auto oldTime = fs::last_write_time(file);
    fs::last_write_time(file, oldTime + std::chrono::seconds(2));

    const auto v3 = provider.value("imageinfo.iso", file, {});
    REQUIRE(v3.has_value());
    CHECK(std::get<Number>(*v3).value == 400);
    CHECK(calls == 2);
}

TEST_CASE("adversarial: cancelled leader never poisons multiple concurrent uncancelled waiters",
          "[adversarial][cache][concurrency]") {
    RecordCache cache;
    const FileIdentity key{.device = 7, .inode = 99, .size = 512, .mtimeNs = 1000, .ctimeNs = 1000};
    std::stop_source leaderStop;
    std::atomic<int> calls{0};
    Gate leaderGate;
    std::latch leaderEntered(1);

    const Loader load = [&](int, std::stop_token stop) -> LoadResult {
        const int call = ++calls;
        if (call == 1) {
            leaderEntered.count_down();
            leaderGate.wait();
        }
        if (stop.stop_requested()) {
            return {LoadOutcome::CancelledOrTransient, nullptr};
        }
        auto rec = std::make_shared<ImageRecord>();
        rec->iso = 99;
        return {LoadOutcome::Loaded, std::move(rec)};
    };

    LoadResult leaderResult;
    std::jthread leader([&] { leaderResult = cache.getOrLoad(key, -1, leaderStop.get_token(), load); });
    leaderEntered.wait();

    constexpr int kWaiters = 4;
    std::vector<LoadResult> waiterResults(kWaiters);
    {
        std::vector<std::jthread> waiters;
        for (int i = 0; i < kWaiters; ++i) {
            waiters.emplace_back([&, i] {
                waiterResults[static_cast<std::size_t>(i)] = cache.getOrLoad(key, -1, {}, load);
            });
        }
        std::this_thread::sleep_for(30ms);
        leaderStop.request_stop();
        leaderGate.open();
        leader.join();
    }

    CHECK(leaderResult.outcome == LoadOutcome::CancelledOrTransient);
    for (const auto &r : waiterResults) {
        REQUIRE(r.outcome == LoadOutcome::Loaded);
        REQUIRE(r.record != nullptr);
        CHECK(r.record->iso == 99);
    }
    CHECK(calls == 2); // cancelled leader + one single-flight retry
}

TEST_CASE("adversarial: concurrent provider burst mixing custom-XMP, EXIF, PNG, and corrupt files",
          "[adversarial][xmp][concurrency]") {
    // Small cache capacity forces continuous LRU eviction and concurrent reloads across threads.
    ImagePropertiesProvider provider(ImagePropertiesProvider::defaultLoader(), 2);

    struct FileCase {
        std::string name;
        std::string field;
        bool expectValue;
    };
    const std::vector<FileCase> cases{
        {"xmp-custom-ns.jpg", "imageinfo.cameraMake", true},
        {"photo-orient6.jpg", "imageinfo.orientation", true},
        {"scan-4032x3024.png", "imageinfo.colorProfile", true},
        {"photo-jfif-dpcm.jpg", "imageinfo.dpi", true},
        {"truncated.jpg", "imageinfo.dpi", false},
        {"garbage.jpg", "imageinfo.cameraMake", false},
        {"not-an-image.txt", "imageinfo.megapixels", false},
    };

    constexpr int kThreads = 12;
    constexpr int kIterations = 30;
    std::atomic<int> failures{0};
    {
        std::vector<std::jthread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < kIterations; ++i) {
                    const auto &c = cases[static_cast<std::size_t>((t + i) % static_cast<int>(cases.size()))];
                    const auto val = provider.value(c.field, test::fixture(c.name), {});
                    if (val.has_value() != c.expectValue) {
                        ++failures;
                    }
                }
            });
        }
    }
    CHECK(failures == 0);
}
