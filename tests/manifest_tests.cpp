#include "image_properties_provider.hpp"
#include "test_support.hpp"

#include <tc4/pluginsdk/manifest.hpp>

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>

#include <vector>

using namespace tc4::pluginsdk;

TEST_CASE("manifest.json parses and matches the provider", "[manifest]") {
    const auto bytes = imageinfo::test::readBytes(TC4_IMAGEINFO_MANIFEST);
    const QByteArray json(reinterpret_cast<const char *>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    CHECK_FALSE(manifestProblem(json).has_value());
    const auto manifest = parseManifest(json);
    REQUIRE(manifest.has_value());
    CHECK(manifest->id == "com.tc4linux.sample.imageinfo");
    CHECK(manifest->types == std::vector<PluginType>{PluginType::Content});
    CHECK(manifest->executable == "ImageInfo");
    CHECK(manifest->version == "1.0.0");

    std::vector<std::string> ids;
    for (const auto &d : imageinfo::ImagePropertiesProvider::descriptors()) {
        ids.push_back(d.id.value);
    }
    CHECK(manifest->fields == ids); // same ids, same order
    for (const auto &field : manifest->fields) {
        CHECK(field.starts_with("imageinfo."));
    }
}
