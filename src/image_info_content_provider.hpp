#pragma once

#include "image_properties_provider.hpp"

#include <tc4/pluginsdk/content_provider.hpp>

namespace imageinfo {

// The SDK adapter: tc4::pluginsdk::ContentProvider over ImagePropertiesProvider.
// Cancellation comes from HostServices::stopToken(); nothing escapes value(),
// so PluginServer never turns a bad file into a wire error.
class ImageInfoContentProvider final : public tc4::pluginsdk::ContentProvider {
  public:
    explicit ImageInfoContentProvider(Loader loader = ImagePropertiesProvider::defaultLoader());

    [[nodiscard]] std::vector<tc4::pluginsdk::FieldDescriptor> fields() const override;
    std::optional<tc4::pluginsdk::FieldValue> value(const tc4::pluginsdk::FieldId &field,
                                                    const std::string &filePath,
                                                    tc4::pluginsdk::HostServices &services) override;

  private:
    ImagePropertiesProvider provider_;
};

} // namespace imageinfo
