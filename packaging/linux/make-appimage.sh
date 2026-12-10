#!/usr/bin/env bash
# Builds the AppImage from an existing build tree (spec 14.3).
#   packaging/linux/make-appimage.sh <build-dir> <out-dir>
# Needs QT_ROOT_DIR (the Qt that the build used). linuxdeploy and its Qt plugin are downloaded at pinned
# releases. The AppImage gets Qt from linuxdeploy, so the tree is installed with OD_BUNDLE_QT=OFF.
set -euo pipefail
build=$(realpath "$1")
out=$(realpath -m "$2")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cmake -S "$(dirname "$0")/../.." -B "$build" -DOD_BUNDLE_QT=OFF -DCMAKE_INSTALL_PREFIX=/usr >/dev/null
cmake --build "$build" --target orchestra_desk
DESTDIR="$work/AppDir" cmake --install "$build" --prefix /usr

tools="$work/tools"
mkdir -p "$tools" "$out"
base=https://github.com/linuxdeploy
curl -fsSL -o "$tools/linuxdeploy" "$base/linuxdeploy/releases/download/1-alpha-20240109-1/linuxdeploy-x86_64.AppImage"
curl -fsSL -o "$tools/linuxdeploy-plugin-qt" \
  "$base/linuxdeploy-plugin-qt/releases/download/1-alpha-20240109-1/linuxdeploy-plugin-qt-x86_64.AppImage"
chmod +x "$tools"/*

export APPIMAGE_EXTRACT_AND_RUN=1  # CI runners have no FUSE
export QMAKE="$QT_ROOT_DIR/bin/qmake"
export LD_LIBRARY_PATH="$QT_ROOT_DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export EXTRA_PLATFORM_PLUGINS="libqwayland-generic.so;libqoffscreen.so"
version=$(grep -m1 -oP 'VERSION \K[0-9.]+' "$(dirname "$0")/../../CMakeLists.txt")
export LINUXDEPLOY_OUTPUT_VERSION="$version"
cd "$out"
PATH="$tools:$PATH" "$tools/linuxdeploy" --appdir "$work/AppDir" --plugin qt --output appimage \
  --desktop-file "$work/AppDir/usr/share/applications/orchestra-desk.desktop" \
  --icon-file "$work/AppDir/usr/share/icons/hicolor/256x256/apps/orchestra-desk.png"
ls -la "$out"
