include(FetchContent)

# Offline: -DFETCHCONTENT_SOURCE_DIR_CATCH2=/path/to/Catch2 (same pin as the SDK's tests).
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
  set(_imageinfo_fc_extra)
  if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    list(APPEND _imageinfo_fc_extra DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  endif()
  FetchContent_Declare(Catch2
    URL      https://github.com/catchorg/Catch2/archive/refs/tags/v3.16.0.tar.gz
    URL_HASH SHA256=0957cae5821b17ce07f0833aaa52b5137643a8382203221f363a8303c109af34
    ${_imageinfo_fc_extra}
  )
  FetchContent_MakeAvailable(Catch2)
endif()

add_executable(imageinfo_tests
  field_format_tests.cpp
  icc_profile_tests.cpp
  header_probe_tests.cpp
  record_cache_tests.cpp
  exiv2_reader_tests.cpp
  image_properties_provider_tests.cpp
  xmp_concurrency_tests.cpp
  manifest_tests.cpp
  plugin_wire_tests.cpp
  adversarial_tests.cpp
)
target_link_libraries(imageinfo_tests
  PRIVATE
    imageinfo_core
    Catch2::Catch2WithMain
    imageinfo_warnings
)
add_dependencies(imageinfo_tests ImageInfo)
target_compile_definitions(imageinfo_tests PRIVATE
  TC4_IMAGEINFO_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
  TC4_IMAGEINFO_MANIFEST="${PROJECT_SOURCE_DIR}/manifest.json"
  TC4_IMAGEINFO_BUNDLE_DIR="$<TARGET_FILE_DIR:ImageInfo>/ImageInfo.tc4lplugin"
)

include(Catch)
catch_discover_tests(imageinfo_tests ADD_TAGS_AS_LABELS DISCOVERY_MODE PRE_TEST)
