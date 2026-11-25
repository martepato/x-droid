#!/bin/bash
# Update the Android running on the phone from out/android over USB (adb),
# without rebooting and without iOS:
#
#   scripts/host/android-update.sh              vendor.img
#   scripts/host/android-update.sh vendor odm   several images
#   RESTART=none scripts/host/android-update.sh only lay the images over
#
# Each image goes into the phone's RAM (/data is a tmpfs on the APFS
# scheme), checked by sha256 against out/android/SHA256SUMS, is loop-mounted
# and bind-mounted over its partition (/vendor, ...). Then SurfaceFlinger is
# restarted, and zygote with it (its onrestart), so SurfaceFlinger, the
# framework and every app load from the new image: enough for Mesa and other
# libraries the framework loads. Services that init started from the old
# image (HALs) keep running it. The overlay lasts until the next reboot;
# the images in the iOS container are not touched. Running it again
# replaces the overlay.
#
# Not for system.img (the root) or vendor_dlkm.img (modules load at boot,
# and the GPU module cannot be unloaded): those need the images copied
# through iOS and a reboot.
#
# adb is Google's platform-tools in .cache (ADB= to use another). The phone
# needs Android up with USB plugged in; the DCSD cable carries USB too.
set -euo pipefail
cd "$(dirname "$0")/../.."
ADB="${ADB:-.cache/platform-tools-dl/platform-tools/adb}"
RESTART="${RESTART:-framework}"   # framework or none
DISPLAY_OFF="${DISPLAY_OFF:-1}"   # 1 = turn the panel off afterwards
OUT=out/android
DIR=/data/local/tmp/xdroid-overlay   # on the phone: the images (RAM)
MNT=/mnt/xdroid-overlay              # on the phone: their mounts
die() { echo "ERROR: $*" >&2; exit 1; }

[ -x "$ADB" ] || die "no adb at $ADB (Google's platform-tools, unpacked into .cache/platform-tools-dl)"
[ $# -gt 0 ] || set -- vendor
for n in "$@"; do
  case "$n" in
    vendor|odm|product|system_ext) ;;
    system) die "system.img is the root file system: copy it through iOS and reboot" ;;
    vendor_dlkm) die "vendor_dlkm.img holds the modules loaded at boot: copy it through iOS and reboot" ;;
    *) die "unknown image $n (vendor, odm, product or system_ext)" ;;
  esac
  [ -f "$OUT/$n.img" ] || die "no $OUT/$n.img"
  ( cd "$OUT" && grep " $n.img\$" SHA256SUMS | shasum -a 256 -c - >/dev/null ) \
    || die "$OUT/$n.img does not match $OUT/SHA256SUMS"
done

"$ADB" wait-for-device
"$ADB" root >/dev/null
"$ADB" wait-for-device
phone() { "$ADB" shell "$1"; }

for n in "$@"; do
  want=$(grep " $n.img\$" "$OUT/SHA256SUMS" | cut -d' ' -f1)
  t=$(date +%s)
  phone "mkdir -p $DIR $MNT/$n"
  "$ADB" push -q "$OUT/$n.img" "$DIR/$n.img.new"
  have=$(phone "sha256sum $DIR/$n.img.new" | cut -d' ' -f1)
  [ "$have" = "$want" ] || die "$n.img arrived damaged ($have)"
  echo "$n.img: pushed and checked in $(( $(date +%s) - t )) s"
  # Take down an earlier overlay: only if the top mount of /$n is the loop
  # device recorded for it (never the partition itself), and any bind
  # mounts of single files inside it.
  phone "
    set -e
    for m in \$(grep ' /$n/' /proc/mounts | cut -d' ' -f2); do umount -l \$m; done
    if [ -f $DIR/$n.loop ]; then
      loop=\$(cat $DIR/$n.loop)
      top=\$(grep ' /$n ' /proc/mounts | tail -1 | cut -d' ' -f1)
      if [ \"\$top\" = \"\$loop\" ]; then umount -l /$n; fi
      umount -l $MNT/$n 2>/dev/null || true
      losetup -d \$loop 2>/dev/null || true
      rm -f $DIR/$n.loop
    fi
    mv $DIR/$n.img.new $DIR/$n.img
    loop=\$(losetup -f -s -r $DIR/$n.img)
    mount -t erofs -o ro \$loop $MNT/$n
    mount --bind $MNT/$n /$n
    echo \$loop > $DIR/$n.loop
    echo \"$n.img: over /$n (\$loop)\"
  "
done

if [ "$RESTART" = framework ]; then
  old=$(phone "pidof system_server" || true)
  phone "setprop ctl.restart surfaceflinger"
  echo "restarting SurfaceFlinger and the framework..."
  for _ in $(seq 120); do
    sleep 1
    new=$(phone "pidof system_server" 2>/dev/null || true)
    if [ -n "$new" ] && [ "$new" != "$old" ] && phone "service check activity" 2>/dev/null | grep -q ": found"; then
      echo "framework up again (system_server $new)"
      break
    fi
  done
  [ "$DISPLAY_OFF" != 1 ] || { sleep 5; phone "input keyevent 223"; }
fi
