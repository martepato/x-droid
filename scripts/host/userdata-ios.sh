#!/bin/bash
# The iOS side of persistent userdata (docs/STORAGE.md), run on the Mac with
# the phone in jailbroken iOS (palera1n -l), over scripts/host/ios-ssh.sh.
#
#   scripts/host/userdata-ios.sh survey          read-only: volumes, mounts,
#                                                 APFS tools and their usage,
#                                                 preboot usage, snapshots
#   scripts/host/userdata-ios.sh fsck [FLAGS]     read-only container check,
#                                                 fsck_apfs -n FLAGS /dev/disk0s1
#   scripts/host/userdata-ios.sh create-volume --yes
#                                                 newfs_apfs -A -v Android: the
#                                                 one change to the container's
#                                                 layout (undo: delete-volume)
#   scripts/host/userdata-ios.sh stage1           test file (pattern A) and the
#                                                 real userdata.img into it
#   scripts/host/userdata-ios.sh verify           after the Android tests: test
#                                                 file back to the Mac and
#                                                 checked, extents and the
#                                                 image's hash unchanged
#   scripts/host/userdata-ios.sh delete-volume --yes
#                                                 undo create-volume (iOS 16 has
#                                                 no apfs_deletefs: xd-ios-file
#                                                 calls APFS.framework's
#                                                 APFSVolumeDelete)
#
# Logs go to logs/userdata-ios-*.log (git-ignored: device names, sizes).
# State (which disk1sN is ours, extents, hashes) stays in .cache/userdata.
# Nothing here touches any volume but the new one; that volume is found by
# the device name recorded at creation and confirmed by its marker file
# android-data/XD-VOLUME before anything is written.
set -euo pipefail
cd "$(dirname "$0")/../.."
SSH=scripts/host/ios-ssh.sh
ST=.cache/userdata
mkdir -p "$ST" logs
LOG=logs/userdata-ios-$(date +%Y%m%d-%H%M%S)-${1:-none}.log
exec > >(tee "$LOG") 2>&1
VOLNAME=Android
MNT=/private/var/mnt/xd-android
DIR=$MNT/android-data
TEST_BLOCKS=65536                       # 256 MiB test file
IMG_BYTES=$(( ${XD_USERDATA_GIB:-16} << 30 ))
# Remote prelude: PATH with the jailbreak's tools, and mounted DEV (prints
# DEV's mount line, status 0 if mounted) without grep, which palera1n's
# rootless shell may lack.
P='export PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin:/System/Library/Filesystems/apfs.fs;
mounted() { mount > /private/var/tmp/xd-mounts; r=1; while read -r a b c; do [ "$a" = "$1" ] && { echo "$a $b $c"; r=0; }; done < /private/var/tmp/xd-mounts; return $r; };'

ios() { "$SSH" "$P $1"; }
# iOS 16 synthesizes the APFS container as its own disk (disk1, volumes
# disk1s1..); disk0s1 is only the physical store, which fsck_apfs checks.
container() {
  local c; c=$(ios 'mount' | awk '$3 == "/private/preboot" {print $1}')
  c=${c%s[0-9]*}
  case "$c" in /dev/disk[0-9]*) echo "$c" ;; *) die "cannot find the APFS container from the preboot mount" ;; esac
}
die() { echo "ERROR: $*" >&2; exit 1; }
voldev() {
  [ -s "$ST/ios-volume" ] || die "no $ST/ios-volume: run create-volume first"
  cat "$ST/ios-volume"
}
tools() {
  [ -x tools/userdata/xd-ios-file ] && [ -x tools/userdata/xd-userdata-mac ] || tools/userdata/build.sh
  "$SSH" 'cat > /var/root/xd-ios-file && chmod 755 /var/root/xd-ios-file' < tools/userdata/xd-ios-file
}
# Mount our volume at $MNT (ro or rw) after checking the marker read-only.
mount_ours() {
  local dev; dev=$(voldev)
  ios "set -e; d=/dev/$dev; mkdir -p $MNT
    if mounted \$d; then echo \"\$d is already mounted\"; exit 1; fi
    mount_apfs -o rdonly \$d $MNT
    if [ ! -f $DIR/XD-VOLUME ]; then umount $MNT; echo \"\$d has no android-data/XD-VOLUME: not ours\"; exit 1; fi
    if [ $1 = rw ]; then umount $MNT; mount_apfs \$d $MNT; fi
    mounted \$d"
}
umount_ours() { ios "sync 2>/dev/null; umount $MNT && echo unmounted $MNT"; }

case "${1:-}" in
survey)
  ios 'echo "== uname"; uname -a
    echo "== mount"; mount
    echo "== disks"; ls -l /dev/disk0* 2>&1
    echo "== df"; df -k 2>&1 || true
    echo "== tools"; for t in newfs_apfs mount_apfs fsck_apfs apfs_deletefs apfs.util snaputil diskutil du dd shasum sha256sum; do printf "%-14s %s\n" $t "$(command -v $t || echo -)"; done
    echo "== apfs.fs"; ls -l /System/Library/Filesystems/apfs.fs/ 2>&1
    echo "== fsck_apfs usage"; fsck_apfs 2>&1 || true
    echo "== newfs_apfs usage"; newfs_apfs 2>&1 || true
    echo "== volume names"; for d in /dev/disk[0-9]s[0-9]*; do printf "%s: " $d; apfs.util -p $d 2>&1 || echo "?"; echo; done
    echo "== preboot"; ls -la /private/preboot /private/preboot/android 2>&1
    du -sk /private/preboot/* 2>/dev/null || echo "(no du)"
    echo "== snapshots"; for m in / /private/preboot /private/var; do echo "-- $m"; snaputil -l $m 2>&1 || true; done'
  echo "survey saved to $LOG"
  ;;
fsck)
  shift
  flags=${*:-}
  echo "fsck_apfs -n $flags /dev/disk0s1 (read-only: -n never repairs)"
  ios "fsck_apfs -n $flags /dev/disk0s1 2>&1; echo \"exit status \$?\"" || true
  echo "saved to $LOG; compare with the baseline log by eye (warnings, error count)"
  ;;
create-volume)
  [ "${2:-}" = --yes ] || die "this adds an APFS volume to iOS's container: run with --yes"
  [ ! -s "$ST/ios-volume" ] || die "$ST/ios-volume exists ($(cat "$ST/ios-volume")): volume already created"
  ios 'command -v newfs_apfs >/dev/null || { echo "no newfs_apfs"; exit 1; }
'
  tools
  C=$(container)
  echo "APFS container: $C"
  ios "/var/root/xd-ios-file delete-volume --probe" || [ -n "${XD_NO_UNDO:-}" ] \
    || die "no way to delete a volume again (APFSVolumeDelete not found): stop (XD_NO_UNDO=1 overrides)"
  before=$(ios "ls ${C}s*" | tr '\n' ' ')
  echo "volumes before: $before"
  ios "newfs_apfs -A -v $VOLNAME $C"
  after=$(ios "ls ${C}s*" | tr '\n' ' ')
  echo "volumes after:  $after"
  new=$(comm -13 <(tr ' ' '\n' <<<"$before" | sort) <(tr ' ' '\n' <<<"$after" | sort) | grep . || true)
  [ "$(printf '%s\n' "$new" | grep -c .)" = 1 ] || die "expected exactly one new volume, got: $new"
  dev=${new#/dev/}
  ios "set -e; d=/dev/$dev; mkdir -p $MNT
    if mounted \$d; then echo \"iOS mounted \$d itself\"; exit 1; fi
    mount_apfs \$d $MNT
    mkdir $DIR
    echo 'x-droid persistent userdata volume (docs/STORAGE.md)' > $DIR/XD-VOLUME
    ls -la $MNT $DIR; sync 2>/dev/null; umount $MNT"
  echo "$dev" > "$ST/ios-volume"
  echo "created $VOLNAME as $dev (recorded in $ST/ios-volume)"
  ;;
stage1)
  tools
  B=tools/userdata/xd-userdata-mac
  [ -f "$ST/pattern-a.img" ] || "$B" gen "$ST/pattern-a.img" $TEST_BLOCKS 1
  if [ ! -f "$ST/userdata.img" ]; then
    python3 scripts/host/userdata-image.py make --size-gib $((IMG_BYTES >> 30))
  fi
  [ "$(stat -f %z "$ST/userdata.img")" = "$IMG_BYTES" ] || die "$ST/userdata.img is not $IMG_BYTES bytes"
  mount_ours rw
  trap 'umount_ours || true' EXIT
  free=$(ios "df -k $MNT 2>/dev/null" | tail -1 | awk '{print $4}')
  need=$(( (IMG_BYTES + (10 << 30)) / 1024 ))
  if [ -z "$free" ]; then
    [ -n "${XD_SKIP_DF:-}" ] || die "no df on iOS: check the container's free space another way (Android: df /mnt/vendor/generic_init/android), then XD_SKIP_DF=1"
  else
    [ "$free" -gt "$need" ] || die "only $free KiB free in the container, want $need (image + 10 GiB)"
  fi
  echo "== test file: pattern A, $TEST_BLOCKS blocks"
  ios "[ ! -e $DIR/userdata-test.img ] || { echo 'userdata-test.img exists'; exit 1; }"
  "$SSH" "cat > $DIR/userdata-test.img" < "$ST/pattern-a.img"
  mac=$(shasum -a 256 "$ST/pattern-a.img" | cut -d' ' -f1)
  ph=$(ios "/var/root/xd-ios-file sha256 $DIR/userdata-test.img" | cut -d' ' -f1)
  [ "$mac" = "$ph" ] || die "test file hash differs: Mac $mac, phone $ph"
  echo "test file hash matches: $mac"
  ios "/var/root/xd-ios-file extents $DIR/userdata-test.img" | tee "$ST/ios-extents-test-1.txt"
  echo "== userdata.img: $IMG_BYTES bytes of zeros, then the ext4 metadata"
  ios "[ ! -e $DIR/userdata.img ] || { echo 'userdata.img exists'; exit 1; }
    /var/root/xd-ios-file create $DIR/userdata.img $IMG_BYTES"
  python3 scripts/host/userdata-image.py stream | "$SSH" "/var/root/xd-ios-file patch $DIR/userdata.img"
  "$SSH" "cat > $DIR/userdata.uuid" < "$ST/userdata.uuid"
  mac=$(python3 scripts/host/userdata-image.py sha256 | cut -d' ' -f1)
  ph=$(ios "/var/root/xd-ios-file sha256 $DIR/userdata.img" | cut -d' ' -f1)
  [ "$mac" = "$ph" ] || die "userdata.img hash differs: Mac $mac, phone $ph"
  echo "$mac" > "$ST/userdata.sha256"
  echo "userdata.img hash matches: $mac"
  ios "/var/root/xd-ios-file extents $DIR/userdata.img" | tee "$ST/ios-extents-userdata-1.txt"
  ios "ls -la $DIR"
  echo "stage1 done; the volume is unmounted again on exit"
  ;;
verify)
  tools
  mount_ours ro
  trap 'umount_ours || true' EXIT
  echo "== test file back to the Mac"
  "$SSH" "cat $DIR/userdata-test.img" > "$ST/test-back.img"
  # After the write test every block holds pattern 2; after the forced-reset
  # test, 2 or 3. Anything else (or a changed length) is a failure.
  tools/userdata/xd-userdata-mac check "$ST/test-back.img" $TEST_BLOCKS 2,3 || die "test file check failed"
  echo "== extents unchanged?"
  ios "/var/root/xd-ios-file extents $DIR/userdata-test.img" > "$ST/ios-extents-test-2.txt"
  ios "/var/root/xd-ios-file extents $DIR/userdata.img" > "$ST/ios-extents-userdata-2.txt"
  diff <(grep ^EXT "$ST/ios-extents-test-1.txt") <(grep ^EXT "$ST/ios-extents-test-2.txt") && echo "test file extents unchanged" \
    || die "test file extents changed: STOP, do not use this volume from Android"
  diff <(grep ^EXT "$ST/ios-extents-userdata-1.txt") <(grep ^EXT "$ST/ios-extents-userdata-2.txt") && echo "userdata.img extents unchanged" \
    || die "userdata.img extents changed: STOP, do not use this volume from Android"
  ph=$(ios "/var/root/xd-ios-file sha256 $DIR/userdata.img" | cut -d' ' -f1)
  [ "$ph" = "$(cat "$ST/userdata.sha256")" ] && echo "userdata.img unchanged (Android only read it)" \
    || echo "NOTE: userdata.img hash changed (expected only after Android used it as /data)"
  echo "verify done; now run: scripts/host/userdata-ios.sh fsck"
  ;;
delete-volume)
  [ "${2:-}" = --yes ] || die "this deletes the Android volume and everything in it: run with --yes"
  dev=$(voldev)
  mount_ours ro
  umount_ours
  tools
  ios "/var/root/xd-ios-file delete-volume /dev/$dev"
  rm -f "$ST/ios-volume"
  echo "deleted $dev"
  ;;
*)
  sed -n '2,24p' "$0"; exit 1 ;;
esac
