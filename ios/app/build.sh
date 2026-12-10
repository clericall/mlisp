#!/bin/sh
# ios/app/build.sh
#
# Builds MLESP.app for a jailbroken iPhone using only clang + the iPhoneOS SDK.
# No Xcode project, no simulator slice, no code signing identity.
#
#   ./build.sh                 # arm64 .app, unsigned
#   ./build.sh --sign          # arm64 .app, ldid with app.entitlements
#   VERSION=0.2.1 ./build.sh   # override CFBundleShortVersionString
#
# Output: ./MLESP.app

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$here"

MIN_IOS=${MIN_IOS:-14.0}
OUT=${OUT:-MLESP.app}
ENT=${ENT:-app.entitlements}
VERSION=${VERSION:-}

SIGN=0
for arg in "$@"; do
    case "$arg" in
        --sign) SIGN=1 ;;
        -h|--help)
            sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *) echo "build.sh: unknown option $arg" >&2; exit 1 ;;
    esac
done

if ! command -v xcrun >/dev/null 2>&1; then
    echo "build.sh: xcrun not found (need macOS + Xcode)" >&2
    exit 1
fi

SDK=$(xcrun --sdk iphoneos --show-sdk-path 2>/dev/null || true)
if [ -z "$SDK" ]; then
    echo "build.sh: iPhoneOS SDK not found (install Xcode)" >&2
    exit 1
fi

CC=$(xcrun --sdk iphoneos --find clang)

echo "==> sdk      $SDK"
echo "==> compiler $CC"
echo "==> target   arm64-apple-ios${MIN_IOS}"

rm -rf "$OUT"
mkdir -p "$OUT"

cp Info.plist "$OUT/Info.plist"
printf 'APPL????' > "$OUT/PkgInfo"
for icon in AppIcon60x60@2x.png AppIcon60x60@3x.png; do
    [ -f "$icon" ] && cp "$icon" "$OUT/$icon"
done

if [ -n "$VERSION" ]; then
    /usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" "$OUT/Info.plist"
    /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $VERSION" "$OUT/Info.plist"
    echo "==> version  $VERSION"
fi

"$CC" \
    -arch arm64 \
    -miphoneos-version-min="$MIN_IOS" \
    -isysroot "$SDK" \
    -fobjc-arc \
    -fblocks \
    -O2 \
    -Wall -Wextra -Wno-unused-parameter \
    -I../../shared \
    -I. \
    -framework UIKit \
    -framework Foundation \
    -framework CoreGraphics \
    -framework QuartzCore \
    -o "$OUT/MLESP" \
    main.m AppDelegate.m Theme.m DaemonClient.m RadarView.m RadarViewController.m

echo "==> built $here/$OUT"

if [ "$SIGN" = "1" ]; then
    if command -v ldid >/dev/null 2>&1; then
        ldid -S"$ENT" "$OUT/MLESP"
        echo "==> signed with ldid -S$ENT"
    else
        echo "build.sh: ldid not found; install it (brew install ldid) or sign on device" >&2
        exit 1
    fi
fi

file "$OUT/MLESP" 2>/dev/null || true
