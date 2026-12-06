#!/bin/sh
# find_profile.sh APP_ID — print the path of the newest provisioning profile that
# Xcode generated for APP_ID (e.g. RP988NK65J.local.mdeditor.app) and that has not
# expired; print nothing and exit 1 if there is none.
#
# Handoff needs the app signed with the team-identifier entitlement, and macOS
# only lets such an app launch when a matching profile is embedded in it.
app_id="$1"
dir="$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"
now=$(date -u +%Y-%m-%dT%H:%M:%SZ)
tmp=$(mktemp -t mdeditor-profile) || exit 1
trap 'rm -f "$tmp"' EXIT
best="" best_exp=""
for f in "$dir"/*.provisionprofile "$dir"/*.mobileprovision; do
    [ -f "$f" ] || continue
    security cms -D -i "$f" > "$tmp" 2>/dev/null || continue
    id=$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:com.apple.application-identifier' "$tmp" 2>/dev/null)
    exp=$(plutil -extract ExpirationDate raw -o - "$tmp" 2>/dev/null)
    platform=$(/usr/libexec/PlistBuddy -c 'Print :Platform:0' "$tmp" 2>/dev/null)
    [ "$id" = "$app_id" ] && [ "$platform" = "OSX" ] || continue
    # ISO 8601 UTC dates compare as strings
    [ "$exp" \> "$now" ] || continue
    if [ -z "$best" ] || [ "$exp" \> "$best_exp" ]; then
        best="$f" best_exp="$exp"
    fi
done
[ -n "$best" ] || exit 1
echo "$best"
