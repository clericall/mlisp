#!/bin/sh
# ios/daemon/build.sh
#
# Cross-compile mlespd for a jailbroken iOS device.
# Must run on macOS with Xcode (or the GitHub macOS runner).
#
#   ./build.sh                 # arm64, unsigned
#   ./build.sh --sign          # arm64 + ldid with daemon.entitlements
#   MIN_IOS=15.0 ./build.sh

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$here"

MIN_IOS=${MIN_IOS:-14.0}
OUT=${OUT:-mlespd}
ENT=${ENT:-daemon.entitlements}

SIGN=0
for arg in "$@"; do
    case "$arg" in
        --sign) SIGN=1 ;;
        -h|--help)
            sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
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

"$CC" \
    -arch arm64 \
    -miphoneos-version-min="$MIN_IOS" \
    -isysroot "$SDK" \
    -O2 \
    -Wall -Wextra \
    -I../../shared \
    -o "$OUT" \
    main.c mach_proc.c

echo "==> built $here/$OUT"

if [ "$SIGN" = "1" ]; then
    if command -v ldid >/dev/null 2>&1; then
        ldid -S"$ENT" "$OUT"
        echo "==> signed with ldid -S$ENT"
    else
        echo "build.sh: ldid not found; install it (brew install ldid) or sign on device" >&2
        exit 1
    fi
fi

file "$OUT" 2>/dev/null || true
