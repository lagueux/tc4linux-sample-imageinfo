#pragma once

#include "image_record.hpp"
#include "record_cache.hpp"

#include <tc4/pluginsdk/content.hpp>

#include <filesystem>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

namespace imageinfo {

// Pure image-metadata provider: no wire, no PluginServer. One header read per
// file version (cached, single-flight) serves every field. value() never throws:
// non-images, unreadable or special files, missing tags and errors are nullopt.
class ImagePropertiesProvider {
  public:
    explicit ImagePropertiesProvider(Loader loader = defaultLoader(),
                                     std::size_t cacheCapacity = RecordCache::kDefaultCapacity);

    [[nodiscard]] static const std::vector<tc4::pluginsdk::FieldDescriptor> &descriptors();
    [[nodiscard]] static Loader defaultLoader();

    [[nodiscard]] std::optional<tc4::pluginsdk::FieldValue>
    value(std::string_view fieldId, const std::filesystem::path &path, std::stop_token stop) noexcept;

    // Shapes one field from a record (exposed for tests).
    [[nodiscard]] static std::optional<tc4::pluginsdk::FieldValue> shape(std::string_view fieldId,
                                                                         const ImageRecord &record);

  private:
    Loader loader_;
    RecordCache cache_;
};

} // namespace imageinfo
