#!/bin/sh
# renew.sh — re-sign and reinstall both apps before their provisioning
# profiles run out (a free Apple developer team's profiles last 7 days, and an
# app installed on the iPad with one stops opening when it expires).
#
#   tools/renew.sh            status, then renew and reinstall the Mac app and the iPad app
#   tools/renew.sh status     only show when the profiles expire and whether the iPad is reachable
#   tools/renew.sh mac        only the Mac app (make profile / make install)
#   tools/renew.sh ipad       only the iPad app (build for the device, install on it)
#   --force                   get new profiles even if the current ones are still good
#
# A profile is renewed when it is missing or expires within RENEW_DAYS (2) days:
# it is moved to build/old-profiles so Xcode makes a new one (with your Apple ID
# in Xcode → Settings → Accounts), and put back if that fails.
#
#   MAC_REPO=…     the Mac app's repository (defaults to this repository)
#   IPAD_DEVICE=…  the iPad's name or identifier (default: the first paired iPad)
set -e
cd "$(dirname "$0")/../.."
ROOT=$(pwd)

TEAM=RP988NK65J
MAC_APP_ID=$TEAM.local.mdeditor.app
IPAD_APP_ID=$TEAM.local.mdeditor.ipad
IPAD_BUNDLE=local.mdeditor.ipad
MAC_REPO=${MAC_REPO:-$ROOT}
RENEW_DAYS=${RENEW_DAYS:-2}
PROFILES=${PROFILES:-"$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"}
BACKUP="$ROOT/build/old-profiles"
DEVICE_BUILD="$ROOT/build/ios-device"
IPAD_APP="$DEVICE_BUILD/Build/Products/Debug-iphoneos/MDEditor.app"

cmd=all force=0
for a in "$@"; do
    case "$a" in
        status|mac|ipad|all) cmd=$a ;;
        --force) force=1 ;;
        -h|--help) sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "未知参数：$a（用 --help 查看用法）" >&2; exit 2 ;;
    esac
done

say() { printf '\n==> %s\n' "$*"; }
die() { printf '\n错误：%s\n' "$*" >&2; exit 1; }

# --- provisioning profiles ---------------------------------------------------

tmp=$(mktemp -t mdeditor-renew) || exit 1
trap 'rm -f "$tmp" "$tmp.json"' EXIT

# profiles APP_ID PLATFORM: "expiry<TAB>path" for each profile Xcode made for it
profiles() {
    for f in "$PROFILES"/*.provisionprofile "$PROFILES"/*.mobileprovision; do
        [ -f "$f" ] || continue
        security cms -D -i "$f" > "$tmp" 2>/dev/null || continue
        id=$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:com.apple.application-identifier' "$tmp" 2>/dev/null \
             || /usr/libexec/PlistBuddy -c 'Print :Entitlements:application-identifier' "$tmp" 2>/dev/null) || continue
        platform=$(/usr/libexec/PlistBuddy -c 'Print :Platform:0' "$tmp" 2>/dev/null)
        [ "$id" = "$1" ] && [ "$platform" = "$2" ] || continue
        printf '%s\t%s\n' "$(plutil -extract ExpirationDate raw -o - "$tmp")" "$f"
    done | sort
}

# newest APP_ID PLATFORM: the expiry (ISO 8601, UTC) of the latest one, or nothing
newest() { profiles "$1" "$2" | tail -1 | cut -f1; }

# A profile is due when missing or expiring within RENEW_DAYS (ISO dates compare as strings).
due() {
    exp=$(newest "$1" "$2")
    [ "$force" = 1 ] || [ -z "$exp" ] || [ ! "$exp" \> "$(date -u -v+"${RENEW_DAYS}"d +%Y-%m-%dT%H:%M:%SZ)" ]
}

local_time() { # ISO 8601 UTC → local time
    s=$([ -n "$1" ] && date -j -u -f %Y-%m-%dT%H:%M:%SZ "$1" +%s 2>/dev/null) && date -r "$s" "+%Y-%m-%d %H:%M" || echo "（没有）"
}

# set_aside APP_ID PLATFORM: move its profiles out of Xcode's way
set_aside() {
    mkdir -p "$BACKUP"
    profiles "$1" "$2" | cut -f2 | while IFS= read -r f; do mv "$f" "$BACKUP/"; done
}

# restore APP_ID PLATFORM: put the set-aside ones back if Xcode made none
restore() {
    [ -n "$(newest "$1" "$2")" ] && return
    for f in "$BACKUP"/*; do [ -f "$f" ] && mv "$f" "$PROFILES/"; done
    echo "（已把原来的描述文件放回）"
}

# --- the iPad ----------------------------------------------------------------

# device: "identifier<TAB>name" of the iPad to install on, or nothing
device() {
    xcrun devicectl list devices --json-output "$tmp.json" >/dev/null 2>&1 || return 0
    python3 -I - "$tmp.json" "${IPAD_DEVICE:-}" <<'EOF'
import json, sys
want = sys.argv[2]
for d in json.load(open(sys.argv[1]))["result"]["devices"]:
    h, c, p = d["hardwareProperties"], d["connectionProperties"], d.get("deviceProperties", {})
    name = p.get("name", "")
    if c.get("pairingState") != "paired" or h.get("deviceType") != "iPad":
        continue
    if want and want not in (name, d["identifier"], h.get("udid")):
        continue
    print(d["identifier"] + "\t" + name + "\t" + h.get("udid", ""))
    break
EOF
}

status() {
    say "当前状态"
    echo "Mac 版描述文件（$MAC_APP_ID）到期：$(local_time "$(newest "$MAC_APP_ID" OSX)")"
    echo "iPad 版描述文件（$IPAD_APP_ID）到期：$(local_time "$(newest "$IPAD_APP_ID" iOS)")"
    dev=$(device)
    if [ -n "$dev" ]; then
        echo "iPad：$(echo "$dev" | cut -f2)（已配对）"
    else
        echo "iPad：没有找到已配对的 iPad"
    fi
    if [ -f /Applications/MDEditor.app/Contents/embedded.provisionprofile ]; then
        echo "/Applications/MDEditor.app：已嵌入描述文件（可以接力）"
    else
        echo "/Applications/MDEditor.app：没有嵌入描述文件（不能接力）"
    fi
}

renew_mac() {
    [ -f "$MAC_REPO/Makefile" ] || die "找不到 Mac 版仓库：$MAC_REPO（可用 MAC_REPO=… 指定）"
    if due "$MAC_APP_ID" OSX; then
        say "Mac 版：生成新的描述文件并重新签名"
        set_aside "$MAC_APP_ID" OSX
        make -C "$MAC_REPO" profile || { restore "$MAC_APP_ID" OSX; die "Mac 版描述文件生成失败（请确认 Xcode → 设置 → 账户里已登录 Apple ID）"; }
    else
        say "Mac 版：描述文件仍然有效，重新构建"
        make -C "$MAC_REPO"
    fi
    say "Mac 版：安装到 /Applications"
    running=$(pgrep -f /Applications/MDEditor.app/Contents/MacOS/MDEditor || true)
    make -C "$MAC_REPO" install
    codesign -d --entitlements - /Applications/MDEditor.app 2>/dev/null | grep -q team-identifier \
        || echo "注意：/Applications/MDEditor.app 没有团队授权，接力不会生效"
    [ -z "$running" ] || echo "MD Editor 正在运行，退出后重新打开才会用上新签名的版本。"
}

renew_ipad() {
    dev=$(device)
    [ -n "$dev" ] || die "没有找到已配对的 iPad：请让 iPad 解锁、和这台 Mac 在同一 Wi‑Fi 或用线连接（也可用 IPAD_DEVICE=… 指定）"
    id=$(echo "$dev" | cut -f1) name=$(echo "$dev" | cut -f2) udid=$(echo "$dev" | cut -f3)
    say "iPad 版：为「$name」构建并签名"
    make ipad-project
    renewing=0
    if due "$IPAD_APP_ID" iOS; then renewing=1; set_aside "$IPAD_APP_ID" iOS; fi
    xcodebuild -quiet -project ipad/MDEditor.xcodeproj -scheme MDEditor -configuration Debug \
        -destination "platform=iOS,id=$udid" -derivedDataPath "$DEVICE_BUILD" \
        -allowProvisioningUpdates -allowProvisioningDeviceRegistration build \
        || { [ "$renewing" = 0 ] || restore "$IPAD_APP_ID" iOS; die "iPad 版构建或签名失败（请确认 Xcode 里已登录 Apple ID）"; }
    say "iPad 版：安装到「$name」"
    xcrun devicectl device install app --device "$id" "$IPAD_APP" \
        || die "安装失败：请解锁 iPad，并确认“设置 → 隐私与安全性 → 开发者模式”已打开"
}

case "$cmd" in
    status) status ;;
    mac) renew_mac; status ;;
    ipad) renew_ipad; status ;;
    all) status; renew_mac; renew_ipad; status ;;
esac
