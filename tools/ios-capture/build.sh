#!/bin/sh
# Build the iOS capture tool (arm64, iOS 16) with the Mac's iOS SDK and sign
# it ad hoc with the entitlements below (palera1n's patched AMFI accepts
# ad-hoc signatures). Output: tools/ios-capture/capture (git-ignored).
set -e
cd "$(dirname "$0")"
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
xcrun --sdk iphoneos clang -isysroot "$SDK" -arch arm64 -miphoneos-version-min=16.0 \
    -fobjc-arc -O1 -framework Foundation -framework Metal -framework IOKit capture.m -o capture
cat > ent.plist <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>platform-application</key><true/>
  <key>com.apple.private.security.no-sandbox</key><true/>
  <key>get-task-allow</key><true/>
  <key>com.apple.security.iokit-user-client-class</key>
  <array>
    <string>AGXDeviceUserClient</string>
    <string>IOGPUDeviceUserClient</string>
    <string>AGXSharedUserClient</string>
    <string>AGXCommandQueue</string>
    <string>IOSurfaceRootUserClient</string>
    <string>IOSurfaceSendRight</string>
  </array>
</dict></plist>
EOF
codesign -f -s - --entitlements ent.plist capture
echo "built $(pwd)/capture"
