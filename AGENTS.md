# tc4linux-sample-imageinfo — Repository Guide

## Purpose & Architecture

`lagueux/tc4linux-sample-imageinfo` is the public, MIT-licensed reference **Content plugin** (`.WDX` equivalent) sample for **tc4linux**. Built on [`lagueux/tc4linux-plugin-sdk`](https://github.com/lagueux/tc4linux-plugin-sdk), it supplies image and EXIF metadata fields for Custom Columns, Find Files search, and Multi-Rename `[=field]` placeholders by reading image headers directly without decoding full pixels.

### Current Repository State
- This repository is currently scaffolded with `LICENSE` and root agent configuration files only. No `CMakeLists.txt`, `make-plugin.sh`, source tree, or GitHub Actions workflows are committed yet.
- Initial implementation (blocked on `lagueux/tc4linux-plugin-sdk` `1.0.0`) is tracked in [`lagueux/tc4linux-sample-imageinfo#1`](https://github.com/lagueux/tc4linux-sample-imageinfo/issues/1).

### Target Architecture
- **Plugin Role:** Out-of-process `ContentProvider` running on `PluginServer` over the SDK 2 length-prefixed JSON `stdin`/`stdout` wire protocol.
- **Metadata Engine:** Pure `ImagePropertiesProvider` backed by `libexiv2` reading headers and EXIF/ICC metadata without full pixel decoding.
- **Collision-Free Namespace (`imageinfo.*`):** Uses `imageinfo.*` field IDs (never `img.*`, which collides with `tc4linux`'s 13 built-in `img.*` fields and is rejected by `FieldPipeline::addProvider()`). Supplies metadata omitted by built-ins (DPI, ICC colour profile, EXIF camera make/model, lens, date taken, exposure/shutter, aperture, ISO, focal length) alongside rendered orientation (honoring EXIF orientation) and megapixels (numeric sort value plus formatted display text).
- **Bundle Output:** `make-plugin.sh` assembles an unpacked universal `ImageInfo.tcplugin/` directory (`Contents/Resources/manifest.json` + `Contents/Linux/ImageInfo`, optional detached Ed25519 minisign seal, zero symlinks) with output destination configurable via `OUT_DIR`.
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

This repository does not yet contain `CMakeLists.txt`, `make-plugin.sh`, or `.github/workflows/`. Update this section with the exact verified commands when [`#1`](https://github.com/lagueux/tc4linux-sample-imageinfo/issues/1) lands.

### Linux Toolchain & Distro Dependencies
- **Compiler & Build Tools:** GCC >= 12 or Clang (C++23), CMake >= 3.22, Ninja
- **System Libraries:**
  - Ubuntu 26.04: `qt6-base-dev`, `libexiv2-dev`
  - Fedora 43: `qt6-qtbase-devel`, `exiv2-devel`
- **SDK & Tests:** `lagueux/tc4linux-plugin-sdk` `1.0.0` (`FetchContent` / `find_package`), Catch2
- **CI:** No GitHub Actions workflows are configured yet.

### Expected Build, Test & Packaging Workflow (once `#1` lands)
```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./make-plugin.sh
```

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
- **Symlink-free `.tcplugin` bundle:** `ImageInfo.tcplugin/` must contain only regular files and directories (`Contents/Resources/manifest.json` and owner-executable `Contents/Linux/ImageInfo`); `tc4linux` rejects any bundle containing symlinks or special files.
