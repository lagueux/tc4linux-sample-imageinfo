#pragma once

#include <tc4/pluginsdk/content.hpp>

#include <array>
#include <cstdint>
#include <string_view>

namespace imageinfo {

// Every id lives under `imageinfo.*`: tc4linux registers the 13 built-in `img.*`
// ids itself, and FieldPipeline skips a plugin field whose id is already owned.
enum class Field : std::uint8_t {
    Dpi,
    ColorProfile,
    CameraMake,
    CameraModel,
    Lens,
    DateTaken,
    ExposureTime,
    Aperture,
    Iso,
    FocalLength,
    Orientation,
    Megapixels,
};

struct FieldSpec {
    Field field;
    std::string_view id;
    std::string_view displayName;
    tc4::pluginsdk::FieldKind kind;
};

using tc4::pluginsdk::FieldKind;

// Display names deliberately differ from the built-in ones ("Orientation",
// "Megapixels", "Resolution (DPI)", "Color Profile") because the host's field
// picker lists entries by display name.
inline constexpr std::array kFieldSpecs{
    FieldSpec{Field::Dpi, "imageinfo.dpi", "Print Resolution (DPI)", FieldKind::Number},
    FieldSpec{Field::ColorProfile, "imageinfo.colorProfile", "Embedded Color Profile", FieldKind::Text},
    FieldSpec{Field::CameraMake, "imageinfo.cameraMake", "Camera Make", FieldKind::Text},
    FieldSpec{Field::CameraModel, "imageinfo.cameraModel", "Camera Model", FieldKind::Text},
    FieldSpec{Field::Lens, "imageinfo.lens", "Lens", FieldKind::Text},
    FieldSpec{Field::DateTaken, "imageinfo.dateTaken", "Date Taken", FieldKind::Date},
    FieldSpec{Field::ExposureTime, "imageinfo.exposureTime", "Exposure Time", FieldKind::Decimal},
    FieldSpec{Field::Aperture, "imageinfo.aperture", "Aperture", FieldKind::Decimal},
    FieldSpec{Field::Iso, "imageinfo.iso", "ISO", FieldKind::Number},
    FieldSpec{Field::FocalLength, "imageinfo.focalLength", "Focal Length", FieldKind::Decimal},
    FieldSpec{Field::Orientation, "imageinfo.orientation", "Rendered Orientation", FieldKind::Text},
    FieldSpec{Field::Megapixels, "imageinfo.megapixels", "Image Megapixels", FieldKind::Decimal},
};

} // namespace imageinfo
