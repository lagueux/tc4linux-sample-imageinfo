# tc4linux image info plugin (content sample)

A [tc4linux](https://github.com/lagueux/tc4binder) **content plugin** (the
`.WDX` equivalent): image and EXIF metadata as **columns** you can sort and
search on, as Find Files fields, and as `[=field]` placeholders in
Multi-Rename. It is built on
[`tc4linux-plugin-sdk`](https://github.com/lagueux/tc4linux-plugin-sdk) 1.0.0
and reads metadata with [exiv2](https://exiv2.org).

A content plugin never displays anything. It answers with *values*; the host
decides where they appear.

## Fields

| Field id | Name | Kind | Example |
|---|---|---|---|
| `imageinfo.dpi` | Print Resolution (DPI) | number | `300` |
| `imageinfo.colorProfile` | Embedded Color Profile | text | `Display P3`, `sRGB` |
| `imageinfo.cameraMake` | Camera Make | text | `Canon` |
| `imageinfo.cameraModel` | Camera Model | text | `EOS R5` |
| `imageinfo.lens` | Lens | text | `RF24-70mm F2.8 L IS USM` |
| `imageinfo.dateTaken` | Date Taken | date | `2024-05-17 14:30:05` |
| `imageinfo.exposureTime` | Exposure Time | decimal | `1/250 s` (sorts by seconds) |
| `imageinfo.aperture` | Aperture | decimal | `f/2.8` (sorts by f-number) |
| `imageinfo.iso` | ISO | number | `400` |
| `imageinfo.focalLength` | Focal Length | decimal | `50 mm` (sorts by mm) |
| `imageinfo.orientation` | Rendered Orientation | text | `Portrait` |
| `imageinfo.megapixels` | Image Megapixels | decimal | `12.2 MP` (sorts by 12.192768) |

Sources: DPI comes from EXIF `XResolution`/`ResolutionUnit`, then the JPEG JFIF
density, then the PNG `pHYs` chunk. The colour profile is the embedded ICC
profile's description (JPEG, PNG, TIFF, WebP), then a PNG `sRGB` chunk, then
EXIF `ColorSpace = sRGB`. Camera, lens, date, exposure, aperture, ISO and focal
length come from EXIF.

## Why `imageinfo.*` and not `img.*`

tc4linux already registers 13 built-in `img.*` fields (`img.width`,
`img.orientation`, `img.dpi`, `img.colorProfile` and so on), and its
`FieldPipeline` gives each field id to the first provider that registers it:
a plugin field with a taken id is skipped with a "duplicate content field"
diagnostic. This sample therefore uses its own `imageinfo.*` namespace and
supplies what the built-ins leave blank or cannot know: DPI, the colour profile,
EXIF camera data, an orientation that honours the EXIF rotation tag, and
megapixels. Display names differ from the built-in ones too, because the column
picker lists fields by name.

## Three decisions worth copying

**Sort by the number, show the text.** Megapixels, exposure, aperture and focal
length come back as decimals carrying their own display string. The column reads
`12.2 MP` or `1/250 s` while sorting uses 12.192768 or 0.004. Formatting a
number into text would lose the ordering (`1/1000 s` would sort before `1/250 s`
as text, but it is the shorter exposure).

**Orientation is the rendered shape.** EXIF orientations 5 to 8 rotate the
picture a quarter turn, so a photo stored 6000x4000 with tag 6 displays as
portrait. The field swaps width and height for those tags; reading only the
stored pixel size would call it landscape.

**Read the header, never the pixels.** exiv2 parses markers, chunks and IFDs
without decoding the image, so a 100-megapixel file costs the same as a
thumbnail. One header read serves all twelve fields: the plugin caches one
record per file version (device, inode, size, mtime, ctime), and concurrent
requests for a new file share a single read.

A file with no value for a field gets a blank cell, never an error: most files
are not images. Non-images, truncated or corrupt headers, unreadable files,
directories and FIFOs all answer blank.

## Build

Dependencies:

- Ubuntu 26.04 / 24.04: `sudo apt-get install cmake ninja-build g++ pkg-config qt6-base-dev libexiv2-dev`
- Fedora 43: `sudo dnf install cmake ninja-build gcc-c++ pkgconf qt6-qtbase-devel exiv2-devel`

exiv2 0.27.5 or later is supported (Ubuntu 24.04 ships 0.27.6, Ubuntu 26.04 and
Fedora 43 ship 0.28.x). The SDK and Catch2 are fetched by CMake.

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

To build offline, point CMake at local checkouts:
`-DFETCHCONTENT_SOURCE_DIR_TC4PLUGINSDK=/path/to/tc4linux-plugin-sdk` and
`-DFETCHCONTENT_SOURCE_DIR_CATCH2=/path/to/Catch2`.

Sanitizers: `-DIMAGEINFO_SANITIZE=asan` (address + undefined) or
`-DIMAGEINFO_SANITIZE=tsan` (thread). They are applied to the SDK too.

## Package and install

```sh
./make-plugin.sh          # release build
./make-plugin.sh debug    # debug build
```

`make-plugin.sh` builds the plugin, checks the bundle, and installs the unpacked
`ImageInfo.tc4lplugin/` directory:

```
ImageInfo.tc4lplugin/
  Contents/Resources/manifest.json
  Contents/Linux/ImageInfo          (mode 0755)
```

The bundle holds regular files and folders only; tc4linux refuses a bundle that
contains a symbolic link or a special file.

### Output location

By default the bundle is installed into `$HOME/Developer/tc4/tc4linux-plugins-uat`,
so it lands at `$HOME/Developer/tc4/tc4linux-plugins-uat/ImageInfo.tc4lplugin`.
Choose another folder with `OUT_DIR`:

```sh
OUT_DIR=/some/folder ./make-plugin.sh
```

Other settings: `BUILD_DIR` (default `build/make-plugin-<config>`) and
`CMAKE_ARGS` (extra CMake arguments). The previous bundle in `OUT_DIR` is
replaced in one rename, so a half-copied bundle is never visible.

### Sealing (optional)

Set `MINISIGN_SECRET_KEY` to a minisign secret key to seal the bundle:
`Contents/CHECKSUMS` (sha256sum format over every file) signed as
`Contents/CHECKSUMS.minisig`, which tc4linux verifies against the public keys in
its `plugins/trusted-keys/` folder. Set `MINISIGN_PUBLIC_KEY` as well to verify
the seal straight after signing. Never commit a secret key.

Then install the bundle in tc4linux with **Configuration > Plugins > Install...**
and switch it on.

## Cancellation and threading

`PluginServer` runs requests on a worker pool and turns the host's `cancel` into
a `std::stop_token`. The provider checks it before opening a file and before
waiting on another request's read, so an abandoned request costs no disk read;
a cancelled read is never cached as blank. Process-wide exiv2 state (the XMP
toolkit, with a mutex-backed lock callback) is set up once before any worker
starts and torn down at exit. stdout carries wire frames only; exiv2's log is
muted (set `IMAGEINFO_DEBUG=1` to see its warnings on stderr).

## Licence

MIT. See `LICENSE`.
