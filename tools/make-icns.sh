#!/bin/sh
# Build MacAPE.icns from the PNGs tools/make-icon.py makes.
#   tools/make-icns.sh [icons folder] [output.icns]
set -e
icons=${1:-src/app/resources/icons}
out=${2:-src/app/resources/macape.icns}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
iconset="$tmp/macape.iconset"
mkdir -p "$iconset"
cp "$icons/tuxape-16.png"  "$iconset/icon_16x16.png"
cp "$icons/tuxape-32.png"  "$iconset/icon_16x16@2x.png"
cp "$icons/tuxape-32.png"  "$iconset/icon_32x32.png"
cp "$icons/tuxape-64.png"  "$iconset/icon_32x32@2x.png"
cp "$icons/tuxape-128.png" "$iconset/icon_128x128.png"
cp "$icons/tuxape-256.png" "$iconset/icon_128x128@2x.png"
cp "$icons/tuxape-256.png" "$iconset/icon_256x256.png"
cp "$icons/tuxape-512.png" "$iconset/icon_256x256@2x.png"
cp "$icons/tuxape-512.png" "$iconset/icon_512x512.png"
sips -z 1024 1024 "$icons/tuxape-512.png" --out "$iconset/icon_512x512@2x.png" >/dev/null
iconutil -c icns "$iconset" -o "$out"
