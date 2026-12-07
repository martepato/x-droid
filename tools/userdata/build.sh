#!/bin/sh
# Build the persistent-userdata test tools (docs/STORAGE.md) on the Mac:
#   xd-userdata          static aarch64 Linux (musl) for the phone's Android
#   xd-userdata-mac      the same source for the Mac (pattern gen/check)
#   xd-ios-file          arm64 iOS 16, ad-hoc signed, for jailbroken iOS
# Outputs are git-ignored. The musl compiler wrapper comes from
# scripts/host/build-mesa-phone.sh (.cache/musl-sysroot/cc-aarch64-musl).
set -e
cd "$(dirname "$0")"
CC_MUSL=../../.cache/musl-sysroot/cc-aarch64-musl
[ -x "$CC_MUSL" ] || { echo "ERROR: $CC_MUSL missing; run scripts/host/build-mesa-phone.sh once" >&2; exit 1; }
W="-O2 -Wall -Wextra -Wno-unused-parameter"
"$CC_MUSL" $W -o xd-userdata xd-userdata.c
/opt/homebrew/opt/llvm/bin/llvm-strip xd-userdata 2>/dev/null || true
clang $W -o xd-userdata-mac xd-userdata.c
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
xcrun --sdk iphoneos clang -isysroot "$SDK" -arch arm64 -miphoneos-version-min=16.0 $W \
  -o xd-ios-file xd-ios-file.c
codesign -f -s - --entitlements ios-ent.plist xd-ios-file
file xd-userdata xd-userdata-mac xd-ios-file
