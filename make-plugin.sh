#!/usr/bin/env bash
# Builds the plugin and installs the unpacked ImageInfo.tc4lplugin bundle.
#
#   ./make-plugin.sh            release build (what you would ship)
#   ./make-plugin.sh debug      faster build, for iterating
#
# Environment:
#   OUT_DIR              where the bundle is installed
#                        (default: $HOME/Developer/tc4/tc4linux-plugins-uat)
#   BUILD_DIR            CMake build directory (default: <repo>/build/make-plugin-<config>)
#   CMAKE_ARGS           extra CMake arguments, e.g.
#                        -DFETCHCONTENT_SOURCE_DIR_TC4PLUGINSDK=/path/to/tc4linux-plugin-sdk
#   MINISIGN_SECRET_KEY  minisign secret key file: seal the bundle (optional)
#   MINISIGN_PUBLIC_KEY  matching public key: verify the seal after signing (optional)
set -euo pipefail

BUNDLE_NAME="ImageInfo.tc4lplugin"
EXECUTABLE="ImageInfo"
PLUGIN_ID="com.tc4linux.sample.imageinfo"

usage() {
  echo "usage: $0 [release|debug]" >&2
  exit 2
}

case "${1:-release}" in
  release) BUILD_TYPE="Release"; CONFIG="release" ;;
  debug) BUILD_TYPE="Debug"; CONFIG="debug" ;;
  *) usage ;;
esac

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build/make-plugin-$CONFIG}"
OUT_DIR="${OUT_DIR:-$HOME/Developer/tc4/tc4linux-plugins-uat}"

die() {
  echo "make-plugin: $*" >&2
  exit 1
}

[ -n "$OUT_DIR" ] || die "OUT_DIR is empty"

# 1. Build (the CMake bundle helper assembles the bundle POST_BUILD).
read -r -a EXTRA_CMAKE_ARGS <<< "${CMAKE_ARGS:-}"
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DIMAGEINFO_BUILD_TESTS=OFF "${EXTRA_CMAKE_ARGS[@]}"
cmake --build "$BUILD_DIR" --target "$EXECUTABLE"

BUILT_BUNDLE="$BUILD_DIR/$BUNDLE_NAME"
[ -d "$BUILT_BUNDLE" ] || die "no bundle at $BUILT_BUNDLE"

# 2. Stage a copy (modes and timestamps preserved, links never followed).
STAGE="$BUILD_DIR/stage"
B="$STAGE/$BUNDLE_NAME"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp -R --no-dereference --preserve=mode,timestamps "$BUILT_BUNDLE" "$B"
rm -f "$B/Contents/CHECKSUMS" "$B/Contents/CHECKSUMS.minisig" # never carry a stale seal
if [ "$CONFIG" = "release" ]; then
  strip --strip-unneeded "$B/Contents/Linux/$EXECUTABLE"
fi
chmod 0755 "$B/Contents/Linux/$EXECUTABLE" # after strip, which may rewrite the file
chmod 0644 "$B/Contents/Resources/manifest.json"

# 3. Validate: regular files and folders only, the expected files, mode 0755, manifest.
validate() {
  local bundle="$1"
  local foreign
  foreign="$(find "$bundle" ! -type f ! -type d -print -quit)"
  [ -z "$foreign" ] || die "bundle contains a link or special file: $foreign"
  [ -f "$bundle/Contents/Resources/manifest.json" ] || die "missing Contents/Resources/manifest.json"
  [ -f "$bundle/Contents/Linux/$EXECUTABLE" ] || die "missing Contents/Linux/$EXECUTABLE"
  [ "$(stat -c %a "$bundle/Contents/Linux/$EXECUTABLE")" = "755" ] || die "executable is not mode 0755"
  local unexpected
  unexpected="$(cd "$bundle" && find . -type f \
    ! -path ./Contents/Resources/manifest.json \
    ! -path "./Contents/Linux/$EXECUTABLE" \
    ! -path ./Contents/CHECKSUMS \
    ! -path ./Contents/CHECKSUMS.minisig -print)"
  [ -z "$unexpected" ] || die "unexpected files in bundle: $unexpected"
  if command -v python3 >/dev/null 2>&1; then
    python3 -I -c '
import json, sys
m = json.load(open(sys.argv[1]))
assert m["id"] == sys.argv[2], "manifest id"
assert m["executable"] == sys.argv[3], "manifest executable"
assert m["types"] == ["content"], "manifest types"
assert all(f.startswith("imageinfo.") for f in m["fields"]), "field namespace"
' "$bundle/Contents/Resources/manifest.json" "$PLUGIN_ID" "$EXECUTABLE" || die "invalid manifest"
  fi
}
validate "$B"

# 4. Optional seal: Contents/CHECKSUMS (sha256sum format, paths relative to the
#    bundle root, every file but the two seal files) signed by minisign.
SEALED="no"
if [ -n "${MINISIGN_SECRET_KEY:-}" ]; then
  command -v minisign >/dev/null 2>&1 || die "MINISIGN_SECRET_KEY is set but minisign is not installed"
  TMP_SUMS="$BUILD_DIR/CHECKSUMS.tmp" # outside the bundle: it can never hash itself
  rm -f "$TMP_SUMS"
  (cd "$B" && find . -type f ! -path ./Contents/CHECKSUMS ! -path ./Contents/CHECKSUMS.minisig -printf '%P\n' \
    | LC_ALL=C sort | while IFS= read -r f; do sha256sum -- "$f"; done) > "$TMP_SUMS"
  mv -f "$TMP_SUMS" "$B/Contents/CHECKSUMS"
  chmod 0644 "$B/Contents/CHECKSUMS"
  minisign -S -s "$MINISIGN_SECRET_KEY" -m "$B/Contents/CHECKSUMS" -x "$B/Contents/CHECKSUMS.minisig" \
    -t "ImageInfo 1.0.0"
  chmod 0644 "$B/Contents/CHECKSUMS.minisig"
  if [ -n "${MINISIGN_PUBLIC_KEY:-}" ]; then
    minisign -V -p "$MINISIGN_PUBLIC_KEY" -m "$B/Contents/CHECKSUMS" -x "$B/Contents/CHECKSUMS.minisig"
  fi
  validate "$B"
  SEALED="yes"
fi

# 5. Install atomically: copy to a sibling, then swap names with rename(2).
mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd -P)"
[ "$OUT_DIR" != "/" ] || die "refusing to install into /"
DEST="$OUT_DIR/$BUNDLE_NAME"
NEW="$OUT_DIR/.$BUNDLE_NAME.new.$$"
OLD="$OUT_DIR/.$BUNDLE_NAME.old.$$"
SWAPPED="no"
cleanup() {
  rm -rf "$NEW"
  if [ "$SWAPPED" = "no" ] && [ -d "$OLD" ] && [ ! -e "$DEST" ]; then
    mv -T "$OLD" "$DEST"
  fi
}
trap cleanup EXIT

cp -R --no-dereference --preserve=mode,timestamps "$B" "$NEW"
validate "$NEW"
if [ -e "$DEST" ] || [ -L "$DEST" ]; then
  mv -T "$DEST" "$OLD"
fi
mv -T "$NEW" "$DEST"
SWAPPED="yes"
rm -rf "$OLD"

echo "built $DEST ($CONFIG, sealed: $SEALED)"
echo "install it in tc4linux with Configuration > Plugins > Install..., then switch it on."
