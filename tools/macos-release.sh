#!/usr/bin/env bash
# Builds, tests and packages MacAPE for macOS. The .zip and .dmg go to
# OUT, release/ by default (tools/macos-package.sh does the bundling and
# signing).
#
#   tools/macos-release.sh [OUT]
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-"$root/release"}
mkdir -p "$out"

cd "$root"
cmake --preset mac
cmake --build build-mac --parallel
ctest --preset mac --output-on-failure
exec tools/macos-package.sh build-mac/src/app/MacAPE.app "$out"
