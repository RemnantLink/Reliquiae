#!/usr/bin/env bash
# Distributed under the MIT software license, see the accompanying file COPYING.
# Assemble a type 2 image from a native, static-Qt depends installation.
set -euo pipefail

appdir="${1:?expected AppDir}"
output="${2:?expected output path}"
arch=$(uname -m)
case "$arch" in
    x86_64) digest=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d ;;
    aarch64) digest=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444 ;;
    *) echo "Unsupported AppImage architecture: $arch" >&2; exit 1 ;;
esac

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl --fail --location --retry 3 -o "$work/runtime" \
    "https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-$arch"
echo "$digest  $work/runtime" | sha256sum --check
ln -s usr/bin/reliquiae-qt "$appdir/AppRun"
cp "$appdir/usr/share/applications/reliquiae-qt.desktop" "$appdir/"
cp "$appdir/usr/share/pixmaps/reliquiae.png" "$appdir/"
ln -s reliquiae.png "$appdir/.DirIcon"
mksquashfs "$appdir" "$work/filesystem" -all-root -noappend -comp gzip
cat "$work/runtime" "$work/filesystem" > "$work/wallet.AppImage"
chmod +x "$work/wallet.AppImage"
# Exercise both static Qt platform plugins without FUSE or a real display.
HOME="$work" QT_QPA_PLATFORM=offscreen "$work/wallet.AppImage" --appimage-extract-and-run -version
HOME="$work" QT_QPA_PLATFORM=xcb xvfb-run -a "$work/wallet.AppImage" --appimage-extract-and-run -version
mv "$work/wallet.AppImage" "$output"
