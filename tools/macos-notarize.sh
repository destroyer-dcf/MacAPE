#!/usr/bin/env bash
# Notarizes and staples a signed MacAPE.app with Apple's notary service.
#
#   tools/macos-notarize.sh APP
#
# Credentials come from one of:
#   NOTARYTOOL_PROFILE              a keychain profile made by
#                                   `xcrun notarytool store-credentials`
#   NOTARYTOOL_KEY_FILE + NOTARYTOOL_KEY_ID + NOTARYTOOL_ISSUER
#                                   an App Store Connect API key (.p8)
#   NOTARYTOOL_APPLE_ID + NOTARYTOOL_PASSWORD + NOTARYTOOL_TEAM_ID
#                                   an Apple ID and app-specific password
set -euo pipefail

app=${1:?usage: tools/macos-notarize.sh APP}
[ -d "$app" ] || { echo "macos-notarize.sh: no app bundle: $app" >&2; exit 1; }
app=$(cd "$(dirname "$app")" && pwd)/$(basename "$app")

cred=()
if [ -n "${NOTARYTOOL_PROFILE:-}" ]; then
    cred=(--keychain-profile "$NOTARYTOOL_PROFILE")
elif [ -n "${NOTARYTOOL_KEY_FILE:-}" ] || [ -n "${NOTARYTOOL_KEY_ID:-}" ] || [ -n "${NOTARYTOOL_ISSUER:-}" ]; then
    [ -n "${NOTARYTOOL_KEY_FILE:-}" ] && [ -n "${NOTARYTOOL_KEY_ID:-}" ] && [ -n "${NOTARYTOOL_ISSUER:-}" ] \
        || { echo "macos-notarize.sh: set NOTARYTOOL_KEY_FILE, NOTARYTOOL_KEY_ID and NOTARYTOOL_ISSUER together" >&2; exit 1; }
    cred=(--key "$NOTARYTOOL_KEY_FILE" --key-id "$NOTARYTOOL_KEY_ID" --issuer "$NOTARYTOOL_ISSUER")
elif [ -n "${NOTARYTOOL_APPLE_ID:-}" ] || [ -n "${NOTARYTOOL_PASSWORD:-}" ] || [ -n "${NOTARYTOOL_TEAM_ID:-}" ]; then
    [ -n "${NOTARYTOOL_APPLE_ID:-}" ] && [ -n "${NOTARYTOOL_PASSWORD:-}" ] && [ -n "${NOTARYTOOL_TEAM_ID:-}" ] \
        || { echo "macos-notarize.sh: set NOTARYTOOL_APPLE_ID, NOTARYTOOL_PASSWORD and NOTARYTOOL_TEAM_ID together" >&2; exit 1; }
    cred=(--apple-id "$NOTARYTOOL_APPLE_ID" --password "$NOTARYTOOL_PASSWORD" --team-id "$NOTARYTOOL_TEAM_ID")
else
    echo "macos-notarize.sh: no notary credentials (set NOTARYTOOL_PROFILE, NOTARYTOOL_KEY_FILE/KEY_ID/ISSUER, or NOTARYTOOL_APPLE_ID/PASSWORD/TEAM_ID)" >&2
    exit 1
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
zip="$work/MacAPE-notarize.zip"
ditto -c -k --sequesterRsrc --keepParent "$app" "$zip"

xcrun notarytool submit "$zip" "${cred[@]}" --wait
xcrun stapler staple "$app"
xcrun stapler validate "$app"
spctl --assess --type execute --verbose=4 "$app"
