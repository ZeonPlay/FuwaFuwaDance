#!/usr/bin/env bash
# Builds FuwaFuwaDance-<version>-x86_64.AppImage from a configured build
# directory (configured with -DCMAKE_INSTALL_PREFIX=/usr, ideally
# -DFFD_BUNDLED_SDL=ON).  Uses linuxdeploy, downloaded if not on PATH.
#   packaging/appimage/build-appimage.sh <build-dir> [<output-dir>]
set -euo pipefail

build_dir=$(realpath "${1:?usage: build-appimage.sh <build-dir> [<output-dir>]}")
out_dir=$(realpath -m "${2:-$build_dir}")
version=$("$build_dir/fuwafuwadance" --version | awk '{print $2}')
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

DESTDIR="$work/AppDir" cmake --install "$build_dir"

linuxdeploy=$(command -v linuxdeploy-x86_64.AppImage || command -v linuxdeploy || true)
if [[ -z $linuxdeploy ]]; then
    linuxdeploy="$work/linuxdeploy-x86_64.AppImage"
    curl -fsSL -o "$linuxdeploy" \
        https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage
    chmod +x "$linuxdeploy"
fi

mkdir -p "$out_dir"
cd "$work"
# libGL / libEGL and the X11 / Wayland client libraries come from the host
# (linuxdeploy's exclude list); SDL loads them at run time.
APPIMAGE_EXTRACT_AND_RUN=1 LDAI_OUTPUT="FuwaFuwaDance-$version-x86_64.AppImage" \
    "$linuxdeploy" --appdir AppDir \
    --desktop-file AppDir/usr/share/applications/fuwafuwadance.desktop \
    --icon-file AppDir/usr/share/icons/hicolor/256x256/apps/fuwafuwadance.png \
    --output appimage
mv "FuwaFuwaDance-$version-x86_64.AppImage" "$out_dir/"
echo "$out_dir/FuwaFuwaDance-$version-x86_64.AppImage"
