#!/usr/bin/env bash
# Packages MacAPE.app for macOS: Qt and SDL are copied into the bundle,
# every outside library reference is rewritten to @rpath, the bundle is
# ad-hoc signed (or with MACOS_SIGN_IDENTITY), and a .zip and a .dmg are
# made in OUT.
#
#   tools/macos-package.sh [APP] [OUT]
#
# APP defaults to build-mac/src/app/MacAPE.app and OUT to release/.
# MACDEPLOYQT overrides the macdeployqt program to use.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
app=${1:-"$root/build-mac/src/app/MacAPE.app"}
[ -d "$app" ] || { echo "macos-package.sh: no app bundle: $app" >&2; exit 1; }
app=$(cd "$(dirname "$app")" && pwd)/$(basename "$app")
out=${2:-"$root/release"}
mkdir -p "$out"
out=$(cd "$out" && pwd)

version=$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' "$root/CMakeLists.txt" | head -1)
[ -n "$version" ] || { echo "macos-package.sh: no VERSION in CMakeLists.txt" >&2; exit 1; }

deployqt=${MACDEPLOYQT:-}
if [ -z "$deployqt" ]; then
    deployqt=$(command -v macdeployqt || true)
fi
if [ -z "$deployqt" ] && [ -n "${QT_ROOT_DIR:-}" ] && [ -x "$QT_ROOT_DIR/bin/macdeployqt" ]; then
    deployqt="$QT_ROOT_DIR/bin/macdeployqt"
fi
if [ -z "$deployqt" ] && command -v brew >/dev/null 2>&1; then
    qt_prefix=$(brew --prefix qt 2>/dev/null || true)
    [ -n "$qt_prefix" ] && [ -x "$qt_prefix/bin/macdeployqt" ] && deployqt="$qt_prefix/bin/macdeployqt"
fi
[ -n "$deployqt" ] && [ -x "$deployqt" ] \
    || { echo "macos-package.sh: macdeployqt not found (set MACDEPLOYQT)" >&2; exit 1; }

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -R "$app" "$work/MacAPE.app"
staged="$work/MacAPE.app"
chmod -R u+w "$staged"

# Qt frameworks, plugins and their own rpaths. The MCP bridge is another
# executable in the bundle and links QtNetwork; deploy it as well.
deploy_args=("$staged" -always-overwrite)
for helper in "$staged/Contents/MacOS/macape-mcp"; do
    [ -x "$helper" ] && deploy_args+=("-executable=$helper")
done
if ! "$deployqt" "${deploy_args[@]}" >"$work/macdeployqt.log" 2>&1; then
    cat "$work/macdeployqt.log" >&2
    exit 1
fi

# Outside libraries (SDL, and whatever Homebrew linked with it) go into
# Contents/Frameworks, and references become @rpath/name.
frameworks="$staged/Contents/Frameworks"
mkdir -p "$frameworks"
machos() {
    find "$staged/Contents" -type f \( -perm -111 -o -name '*.dylib' \) -print0 \
        | while IFS= read -r -d '' file; do
            if file -b "$file" 2>/dev/null | grep -q 'Mach-O'; then
                printf '%s\0' "$file"
            fi
        done
}
copy_external() {
    local changed=1
    while [ "$changed" -eq 1 ]; do
        changed=0
        while IFS= read -r -d '' file; do
            while IFS= read -r dep; do
                case "$dep" in
                    /System/*|/usr/lib/*|@*) continue ;;
                esac
                [ -e "$dep" ] || continue
                base=$(basename "$dep")
                dest="$frameworks/$base"
                if [ ! -e "$dest" ]; then
                    cp "$dep" "$dest"
                    chmod u+w "$dest"
                    install_name_tool -id "@rpath/$base" "$dest"
                    changed=1
                fi
            done < <(otool -L "$file" | tail -n +2 | awk '{print $1}')
        done < <(machos)
    done
    while IFS= read -r -d '' file; do
        while IFS= read -r dep; do
            case "$dep" in
                /System/*|/usr/lib/*|@*) continue ;;
            esac
            base=$(basename "$dep")
            if [ -e "$frameworks/$base" ]; then
                install_name_tool -change "$dep" "@rpath/$base" "$file"
            fi
        done < <(otool -L "$file" | tail -n +2 | awk '{print $1}')
    done < <(machos)
}
copy_external

# Homebrew's sdl2-compat (libSDL2 2.32) loads SDL3 at run time with
# dlopen, first from @loader_path/libSDL3.dylib; carry SDL3 beside it.
sdl2="$frameworks/libSDL2-2.0.0.dylib"
if [ -f "$sdl2" ] && strings "$sdl2" | grep -q 'SDL3\.dylib'; then
    sdl3=
    for candidate in "$(brew --prefix sdl3 2>/dev/null || true)/lib/libSDL3.0.dylib" \
                     /opt/homebrew/opt/sdl3/lib/libSDL3.0.dylib \
                     /usr/local/opt/sdl3/lib/libSDL3.0.dylib; do
        [ -f "$candidate" ] && { sdl3="$candidate"; break; }
    done
    [ -n "$sdl3" ] || { echo "macos-package.sh: SDL3 not found for sdl2-compat" >&2; exit 1; }
    cp "$sdl3" "$frameworks/libSDL3.0.dylib"
    chmod u+w "$frameworks/libSDL3.0.dylib"
    install_name_tool -id '@rpath/libSDL3.0.dylib' "$frameworks/libSDL3.0.dylib"
    ln -sf libSDL3.0.dylib "$frameworks/libSDL3.dylib"
fi

# Drop Qt plugins whose frameworks were not deployed (Svg, Pdf, virtual
# keyboard): the program does not use them and they would not load.
for plugin in "$staged/Contents/PlugIns"/*/*.dylib; do
    [ -f "$plugin" ] || continue
    missing=0
    while IFS= read -r dep; do
        case "$dep" in
            @rpath/*)
                base=${dep#@rpath/}
                base=${base%%/*}
                if [ ! -e "$frameworks/$base" ]; then
                    missing=1
                fi
                ;;
        esac
    done < <(otool -L "$plugin" | tail -n +2 | awk '{print $1}')
    [ "$missing" -eq 1 ] && rm -f "$plugin"
done

main_exe=$(find "$staged/Contents/MacOS" -type f -perm -111 ! -name 'macape-mcp' | head -1)
[ -n "$main_exe" ] || { echo "macos-package.sh: no executable in $staged/Contents/MacOS" >&2; exit 1; }
while IFS= read -r exe; do
    if ! otool -l "$exe" | grep -q '@executable_path/../Frameworks'; then
        install_name_tool -add_rpath '@executable_path/../Frameworks' "$exe"
    fi
done < <(find "$staged/Contents/MacOS" -type f -perm -111)

# The licence and attribution, inside the bundle as well as in the repro.
for doc in LICENSE NOTICE; do
    [ -f "$root/$doc" ] && cp "$root/$doc" "$staged/Contents/Resources/$doc"
done

# Developer ID signing is hardened and timestamped; the ad-hoc fallback
# keeps the same entitlements so MacAPE's own plug-ins still load.
identity=${MACOS_SIGN_IDENTITY:--}
entitlements="$root/src/app/MacAPE.entitlements"
sign=(--force --deep --options runtime --entitlements "$entitlements")
if [ "$identity" != "-" ]; then
    sign+=(--timestamp)
fi
if ! codesign "${sign[@]}" --sign "$identity" "$staged" >"$work/codesign.log" 2>&1; then
    cat "$work/codesign.log" >&2
    exit 1
fi
codesign --verify --deep --strict "$staged"

# Notarize and staple the app when credentials are given, before the
# archive and disk image are made from it.
if [ -n "${NOTARYTOOL_PROFILE:-}" ] || [ -n "${NOTARYTOOL_KEY_FILE:-}" ] || [ -n "${NOTARYTOOL_KEY_ID:-}" ] \
    || [ -n "${NOTARYTOOL_ISSUER:-}" ] || [ -n "${NOTARYTOOL_APPLE_ID:-}" ] || [ -n "${NOTARYTOOL_PASSWORD:-}" ] \
    || [ -n "${NOTARYTOOL_TEAM_ID:-}" ]; then
    [ "$identity" != "-" ] || { echo "macos-package.sh: notarization needs a Developer ID identity" >&2; exit 1; }
    "$root/tools/macos-notarize.sh" "$staged"
fi

arch=$(lipo -archs "$main_exe" | tr ' ' '_')
name="MacAPE-${version}-macos-${arch}"
zip="$out/$name.zip"
dmg="$out/$name.dmg"
rm -f "$zip" "$dmg"

ditto -c -k --sequesterRsrc --keepParent "$staged" "$zip"

dmg_dir="$work/dmg"
mkdir -p "$dmg_dir"
cp -R "$staged" "$dmg_dir/"
ln -s /Applications "$dmg_dir/Applications"
hdiutil create -volname "MacAPE $version" -srcfolder "$dmg_dir" -ov -format UDZO "$dmg" >/dev/null
hdiutil verify "$dmg" >/dev/null

echo "$zip"
echo "$dmg"
