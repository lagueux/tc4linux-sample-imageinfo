cmake_minimum_required(VERSION 3.22)

project(tc4linux_sample_imageinfo
  VERSION 1.0.0
  DESCRIPTION "Image and EXIF properties content plugin sample for tc4linux"
  LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(IMAGEINFO_BUILD_TESTS "Build the Catch2 unit and wire tests" ${PROJECT_IS_TOP_LEVEL})
option(IMAGEINFO_WERROR "Treat compiler warnings as errors" OFF)
option(IMAGEINFO_USE_SYSTEM_SDK "Use an installed tc4pluginsdk (find_package) instead of FetchContent" OFF)

# tc4linux-plugin-sdk 1.0.0, pinned by full commit SHA.
set(TC4_PLUGINSDK_GIT_TAG "c49251b81e75b3c96a28e90a631e1682cd1edbe6"
  CACHE STRING "tc4linux-plugin-sdk git ref (1.0.0)")

# Sanitizers: a STRING cache variable (option() would create a BOOL).
# Accepted values: "" | "address,undefined" (alias "asan") | "thread" (alias "tsan").
# Applied globally BEFORE the SDK is added so tc4_pluginsdk is instrumented too.
set(IMAGEINFO_SANITIZE "" CACHE STRING "Sanitizers: '', 'address,undefined' (asan) or 'thread' (tsan)")
set_property(CACHE IMAGEINFO_SANITIZE PROPERTY STRINGS "" "address,undefined" "asan" "thread" "tsan")
if(IMAGEINFO_SANITIZE STREQUAL "asan")
  set(_imageinfo_sanitize "address,undefined")
elseif(IMAGEINFO_SANITIZE STREQUAL "tsan")
  set(_imageinfo_sanitize "thread")
else()
  set(_imageinfo_sanitize "${IMAGEINFO_SANITIZE}")
endif()
if(_imageinfo_sanitize)
  if(_imageinfo_sanitize MATCHES "thread" AND _imageinfo_sanitize MATCHES "address")
    message(FATAL_ERROR "IMAGEINFO_SANITIZE: thread cannot be combined with address")
  endif()
  message(STATUS "imageinfo: sanitizers enabled: ${_imageinfo_sanitize}")
  add_compile_options(-fsanitize=${_imageinfo_sanitize} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${_imageinfo_sanitize})
endif()

find_package(Qt6 REQUIRED COMPONENTS Core)
find_package(PkgConfig REQUIRED)
pkg_check_modules(EXIV2 REQUIRED IMPORTED_TARGET exiv2>=0.27.5)
message(STATUS "imageinfo: exiv2 ${EXIV2_VERSION}")

if(IMAGEINFO_USE_SYSTEM_SDK)
  find_package(tc4pluginsdk 1.0 REQUIRED CONFIG)
else()
  include(FetchContent)
  # Offline / local checkout: -DFETCHCONTENT_SOURCE_DIR_TC4PLUGINSDK=/path/to/tc4linux-plugin-sdk
  FetchContent_Declare(tc4pluginsdk
    GIT_REPOSITORY https://github.com/lagueux/tc4linux-plugin-sdk.git
    GIT_TAG        ${TC4_PLUGINSDK_GIT_TAG} # 1.0.0
  )
  FetchContent_MakeAvailable(tc4pluginsdk)
endif()

add_library(imageinfo_warnings INTERFACE)
target_compile_options(imageinfo_warnings INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast -Wcast-align
  -Woverloaded-virtual -Wconversion -Wsign-conversion -Wnull-dereference
  -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough
)
if(IMAGEINFO_WERROR)
  target_compile_options(imageinfo_warnings INTERFACE -Werror)
endif()

add_library(imageinfo_core STATIC
  src/exiv2_compat.cpp
  src/exiv2_reader.cpp
  src/field_format.cpp
  src/header_probe.cpp
  src/icc_profile.cpp
  src/image_info_content_provider.cpp
  src/image_properties_provider.cpp
  src/record_cache.cpp
)
target_include_directories(imageinfo_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(imageinfo_core
  PUBLIC tc4::pluginsdk Qt6::Core PkgConfig::EXIV2
  PRIVATE imageinfo_warnings
)

add_executable(ImageInfo src/main.cpp)
target_link_libraries(ImageInfo PRIVATE imageinfo_core imageinfo_warnings)

tc4_pluginsdk_add_tc4lplugin_bundle(
  TARGET ImageInfo
  BUNDLE_NAME ImageInfo
  MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json"
)
# The bundle is assembled POST_BUILD: a manifest-only edit must relink to re-run it.
set_property(TARGET ImageInfo APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json")

if(IMAGEINFO_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
