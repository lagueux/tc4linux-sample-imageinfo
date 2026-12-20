#include "image_info_content_provider.hpp"

namespace imageinfo {

ImageInfoContentProvider::ImageInfoContentProvider(Loader loader) : provider_(std::move(loader)) {}

std::vector<tc4::pluginsdk::FieldDescriptor> ImageInfoContentProvider::fields() const {
    return ImagePropertiesProvider::descriptors();
}

std::optional<tc4::pluginsdk::FieldValue>
ImageInfoContentProvider::value(const tc4::pluginsdk::FieldId &field, const std::string &filePath,
                                tc4::pluginsdk::HostServices &services) {
    try {
        return provider_.value(field.value, std::filesystem::path(filePath), services.stopToken());
    } catch (...) {
        return std::nullopt; // a blank cell, never a wire error
    }
}

} // namespace imageinfo
