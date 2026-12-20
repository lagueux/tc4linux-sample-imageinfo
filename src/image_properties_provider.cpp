#include "image_properties_provider.hpp"

#include "exiv2_reader.hpp"
#include "field_format.hpp"
#include "field_ids.hpp"

#include <cmath>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace imageinfo {
namespace {

using namespace tc4::pluginsdk;

std::optional<Field> fieldNamed(std::string_view id) {
    for (const auto &spec : kFieldSpecs) {
        if (spec.id == id) {
            return spec.field;
        }
    }
    return std::nullopt;
}

class UniqueFd {
  public:
    explicit UniqueFd(int fd) : fd_(fd) {}
    ~UniqueFd() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;
    UniqueFd(UniqueFd &&) = delete;
    UniqueFd &operator=(UniqueFd &&) = delete;
    [[nodiscard]] int get() const noexcept { return fd_; }

  private:
    int fd_;
};

std::optional<FieldValue> decimal(double value, std::string display) {
    if (!std::isfinite(value)) {
        return std::nullopt;
    }
    return Decimal{.value = value, .display = std::move(display)};
}

std::optional<FieldValue> text(const std::optional<std::string> &value) {
    if (!value) {
        return std::nullopt;
    }
    return Text{.value = *value};
}

} // namespace

ImagePropertiesProvider::ImagePropertiesProvider(Loader loader, std::size_t cacheCapacity)
    : loader_(std::move(loader)), cache_(cacheCapacity) {}

Loader ImagePropertiesProvider::defaultLoader() { return &readImageRecord; }

const std::vector<FieldDescriptor> &ImagePropertiesProvider::descriptors() {
    static const std::vector<FieldDescriptor> descriptors = [] {
        std::vector<FieldDescriptor> out;
        out.reserve(kFieldSpecs.size());
        for (const auto &spec : kFieldSpecs) {
            out.push_back(FieldDescriptor{.id = FieldId{.value = std::string(spec.id)},
                                          .displayName = std::string(spec.displayName),
                                          .kind = spec.kind});
        }
        return out;
    }();
    return descriptors;
}

std::optional<FieldValue> ImagePropertiesProvider::shape(std::string_view fieldId,
                                                         const ImageRecord &record) {
    const auto field = fieldNamed(fieldId);
    if (!field) {
        return std::nullopt;
    }
    switch (*field) {
    case Field::Dpi:
        return record.dpi ? std::optional<FieldValue>(Number{.value = *record.dpi}) : std::nullopt;
    case Field::ColorProfile:
        return text(record.colorProfile);
    case Field::CameraMake:
        return text(record.cameraMake);
    case Field::CameraModel:
        return text(record.cameraModel);
    case Field::Lens:
        return text(record.lens);
    case Field::DateTaken:
        if (record.dateTakenUnix && std::isfinite(*record.dateTakenUnix)) {
            return Date{.unixSeconds = *record.dateTakenUnix};
        }
        return std::nullopt;
    case Field::ExposureTime:
        if (record.exposureSeconds && format::validExposure(*record.exposureSeconds)) {
            return decimal(*record.exposureSeconds, format::exposureDisplay(*record.exposureSeconds));
        }
        return std::nullopt;
    case Field::Aperture:
        if (record.fNumber && format::validFNumber(*record.fNumber)) {
            return decimal(*record.fNumber, format::apertureDisplay(*record.fNumber));
        }
        return std::nullopt;
    case Field::Iso:
        return record.iso ? std::optional<FieldValue>(Number{.value = *record.iso}) : std::nullopt;
    case Field::FocalLength:
        if (record.focalLengthMm && format::validFocalLength(*record.focalLengthMm)) {
            return decimal(*record.focalLengthMm, format::focalLengthDisplay(*record.focalLengthMm));
        }
        return std::nullopt;
    case Field::Orientation:
    case Field::Megapixels: {
        if (!record.storedWidth || !record.storedHeight) {
            return std::nullopt;
        }
        const auto [width, height] =
            format::renderedDimensions(*record.storedWidth, *record.storedHeight, record.exifOrientation);
        if (*field == Field::Orientation) {
            return Text{.value = format::orientationName(width, height)};
        }
        const double mp = format::megapixels(width, height);
        return decimal(mp, format::megapixelsDisplay(mp));
    }
    }
    return std::nullopt;
}

std::optional<FieldValue> ImagePropertiesProvider::value(std::string_view fieldId,
                                                         const std::filesystem::path &path,
                                                         std::stop_token stop) noexcept {
    try {
        if (!fieldNamed(fieldId) || stop.stop_requested() || path.empty() || !path.is_absolute()) {
            return std::nullopt;
        }
        // O_NONBLOCK: a FIFO or device can never hang this worker.
        const UniqueFd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY));
        if (fd.get() < 0) {
            return std::nullopt;
        }
        struct stat st {};
        if (::fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
            return std::nullopt;
        }
        const FileIdentity key{
            .device = static_cast<std::uint64_t>(st.st_dev),
            .inode = static_cast<std::uint64_t>(st.st_ino),
            .size = static_cast<std::int64_t>(st.st_size),
            .mtimeNs = static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1'000'000'000 + st.st_mtim.tv_nsec,
            .ctimeNs = static_cast<std::int64_t>(st.st_ctim.tv_sec) * 1'000'000'000 + st.st_ctim.tv_nsec,
        };
        const LoadResult result = cache_.getOrLoad(key, fd.get(), stop, loader_);
        if (result.outcome != LoadOutcome::Loaded || !result.record || stop.stop_requested()) {
            return std::nullopt;
        }
        return shape(fieldId, *result.record);
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace imageinfo
