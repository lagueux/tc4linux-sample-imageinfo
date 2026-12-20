# tc4linux-sample-imageinfo — Repository Guide

## Purpose & Architecture

`lagueux/tc4linux-sample-imageinfo` is the public, MIT-licensed reference **Content plugin** (`.WDX` equivalent) sample for **tc4linux**. Built on [`lagueux/tc4linux-plugin-sdk`](https://github.com/lagueux/tc4linux-plugin-sdk), it supplies image and EXIF metadata fields for Custom Columns, Find Files search, and Multi-Rename `[=field]` placeholders by reading image headers directly without decoding full pixels.

### Current Repository State
- Implemented in [`#1`](https://github.com/lagueux/tc4linux-sample-imageinfo/issues/1): `CMakeLists.txt`, `src/`, `manifest.json`, `make-plugin.sh`, `tests/` (Catch2 unit + spawned-binary wire tests, synthetic fixtures in `tests/fixtures/`), and `.github/workflows/ci.yml`.
- Source map: `src/field_ids.hpp` (the 12 `imageinfo.*` descriptors, single source of truth), `src/image_properties_provider.*` (pure provider), `src/image_info_content_provider.*` (SDK adapter), `src/record_cache.*` (LRU + single-flight), `src/exiv2_reader.*` + `src/exiv2_compat.*` (the only exiv2 code; 0.27/0.28 shims and the `Exiv2Runtime` XMP init), `src/header_probe.*` (PNG pHYs/sRGB, JPEG JFIF), `src/icc_profile.*` (ICC `desc`), `src/field_format.*` (pure formatting and EXIF date parsing).

### Target Architecture
- **Plugin Role:** Out-of-process `ContentProvider` running on `PluginServer` over the SDK 2 length-prefixed JSON `stdin`/`stdout` wire protocol.
- **Metadata Engine:** Pure `ImagePropertiesProvider` backed by `libexiv2` reading headers and EXIF/ICC metadata without full pixel decoding.
- **Collision-Free Namespace (`imageinfo.*`):** Uses `imageinfo.*` field IDs (never `img.*`, which collides with `tc4linux`'s 13 built-in `img.*` fields and is rejected by `FieldPipeline::addProvider()`). Supplies metadata omitted by built-ins (DPI, ICC colour profile, EXIF camera make/model, lens, date taken, exposure/shutter, aperture, ISO, focal length) alongside rendered orientation (honoring EXIF orientation) and megapixels (numeric sort value plus formatted display text).
- **Bundle Output:** `make-plugin.sh` assembles an unpacked universal `ImageInfo.tc4lplugin/` directory (`Contents/Resources/manifest.json` + `Contents/Linux/ImageInfo`, optional detached Ed25519 minisign seal, zero symlinks) with output destination configurable via `OUT_DIR` (default `$HOME/Developer/tc4/tc4linux-plugins-uat`).
- **Stack:** C++23, `Qt6::Core` (no `Qt6::Widgets`), `tc4::pluginsdk` (`1.0.0` via CMake `FetchContent` / `find_package`), `libexiv2`, CMake >= 3.22, Ninja, Catch2, `x86_64` Linux.

## Links

- **Repository:** https://github.com/lagueux/tc4linux-sample-imageinfo
- **GitHub Project Kanban Board:** https://github.com/users/lagueux/projects/13 (`tc4linux-sdk`)
- **Product Binder:** https://github.com/lagueux/tc4binder
  - Master specification: https://github.com/lagueux/tc4binder/blob/main/tc4--specs.md
  - Linux Plugin System specification (§6): https://github.com/lagueux/tc4binder/blob/main/tc4linux/tc4linux--specs.md#6-plugins
    - §6.1 The wire (`#61-the-wire`), §6.2 Bundle layout (`#62-bundle-layout`), §6.5 Content adapter & built-in `img.*` fields (`#65-the-four-adapters`)
- **Plugin SDK:** https://github.com/lagueux/tc4linux-plugin-sdk
- **Reference macOS Sample:** https://github.com/lagueux/tc4mac-sample-imageinfo

## Build, Test & Preflight Commands

### Linux Toolchain & Distro Dependencies
- **Compiler & Build Tools:** GCC >= 12 or Clang (C++23), CMake >= 3.22, Ninja, pkg-config
- **System Libraries:**
  - Ubuntu 26.04 / 24.04: `qt6-base-dev`, `libexiv2-dev` (exiv2 0.28.x on 26.04, 0.27.6 on 24.04; >= 0.27.5 required)
  - Fedora 43: `qt6-qtbase-devel`, `exiv2-devel`
- **SDK & Tests:** `lagueux/tc4linux-plugin-sdk` `1.0.0` pinned by full SHA `c49251b81e75b3c96a28e90a631e1682cd1edbe6` (`FetchContent`; `-DIMAGEINFO_USE_SYSTEM_SDK=ON` for `find_package`), Catch2 v3.16.0 (`find_package` or pinned `FetchContent`)
- **CI:** `.github/workflows/ci.yml` on GitHub-hosted `ubuntu-24.04` only (public repo; never a self-hosted runner): GCC and Clang `-Werror` build + `ctest` + `shellcheck` + `make-plugin.sh` bundle checks, plus Clang ASan+UBSan and TSan jobs. `actions/checkout` is pinned by commit SHA.

### Verified Build, Test & Packaging Commands
```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DIMAGEINFO_WERROR=ON
cmake --build build
ctest --test-dir build --output-on-failure

# Clang
cmake -S . -B build-clang -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DIMAGEINFO_WERROR=ON
cmake --build build-clang && ctest --test-dir build-clang --output-on-failure

# Sanitizers (applied to the SDK too): asan = address+undefined, tsan = thread
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DIMAGEINFO_SANITIZE=asan
cmake --build build-asan && ASAN_OPTIONS=detect_leaks=1 ctest --test-dir build-asan --output-on-failure
cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DIMAGEINFO_SANITIZE=tsan
cmake --build build-tsan && TSAN_OPTIONS=halt_on_error=1 setarch x86_64 -R ctest --test-dir build-tsan --output-on-failure

shellcheck make-plugin.sh
./make-plugin.sh          # release; installs $OUT_DIR/ImageInfo.tc4lplugin
./make-plugin.sh debug
```
- Offline builds: `-DFETCHCONTENT_SOURCE_DIR_TC4PLUGINSDK=<sdk checkout>` and `-DFETCHCONTENT_SOURCE_DIR_CATCH2=<Catch2 checkout>` (never commit local paths).
- Local TSan: `setarch x86_64 -R` avoids the high-entropy-ASLR "unexpected memory mapping" abort without `sudo`. Clang TSan needs `libclang-rt-<ver>-dev`; GCC TSan needs only `libtsan`.
- Test labels come from Catch2 tags (`ctest -L cache|provider|reader|xmp|wire|...`).
- Fixtures are regenerated only by hand with `python3 -I tests/fixtures/generate_fixtures.py` (Pillow); outputs are committed.

## Hard Invariants

- **No AI attribution lines:** Never include AI attribution anywhere in commits, PR titles, PR bodies, code, or docs (no AI co-author trailers or tool-attribution footers).
- **Squash-merge only:** Pull requests merge into `main` by squash-merge only.
- **Red -> Green regression test on bug fixes:** Every bug fix must add a regression test proven to fail before the fix and pass after.
- **Never commit secrets:** Never commit tokens, credentials, private signing keys, or `.env`/`.env.local` files.
- **Never run `git clean -x` or `git clean -X`:** They destroy gitignored local tooling directories (`.claude/`, `.codex/`).
- **Public MIT hygiene:** Keep all code, test fixtures, and docs suitable for public MIT distribution; never commit proprietary `tc4linux` internals or machine-specific local paths.
- **Collision-free `imageinfo.*` field IDs:** Never register `img.*` field IDs; `tc4linux` already owns built-in `img.*` and rejects duplicate field IDs in `FieldPipeline`.
- **Header-only reads and blank fallback:** Read image headers/metadata without decoding full pixels; non-images, unreadable headers, and missing EXIF/ICC tags must return blank (`std::nullopt`), never an error, and honor `std::stop_token` cancellation.
- **Wire & stdout discipline:** Never write logs to `stdout` (reserved exclusively for SDK 2 wire frames; log to `stderr`).
- **Symlink-free `.tc4lplugin` bundle:** `ImageInfo.tc4lplugin/` must contain only regular files and directories (`Contents/Resources/manifest.json` and owner-executable `Contents/Linux/ImageInfo`); `tc4linux` rejects any bundle containing symlinks or special files.
