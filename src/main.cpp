// ImageInfo: a tc4linux content plugin (WDX equivalent). It answers field
// values, never anything drawn; the host shows them as columns, Find Files
// fields and Multi-Rename [=field] placeholders. PluginServer owns framing,
// the hello handshake, concurrent dispatch and the host's cancel. stdout is
// reserved for wire frames; nothing here writes to it.

#include "exiv2_runtime.hpp"
#include "image_info_content_provider.hpp"

#include <tc4/pluginsdk/plugin_server.hpp>

#include <memory>

int main() {
    // Process-global exiv2 setup before any worker thread exists.
    imageinfo::ensureExiv2Runtime();

    tc4::pluginsdk::PluginServer server(tc4::pluginsdk::PluginServerConfig{
        .id = "com.tc4linux.sample.imageinfo",
        .displayName = "Image Info (sample)",
        .content = std::make_shared<imageinfo::ImageInfoContentProvider>(),
    });
    return server.run();
}
