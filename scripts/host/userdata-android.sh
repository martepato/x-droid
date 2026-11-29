#!/bin/bash
# The Android side of the persistent-userdata tests (docs/STORAGE.md), run on
# the Mac with the phone in Android (any current build; adb shell is root).
#
#   scripts/host/userdata-android.sh selftest    before any iOS session: FIEMAP
#                                                 and dm-linear on vendor.img,
#                                                 read-only
#   scripts/host/userdata-android.sh readonly    stage 4: no writes anywhere
#   scripts/host/userdata-android.sh write       stage 5: pattern 2 into the
#                                                 test file's blocks only
#   scripts/host/userdata-android.sh reset-test  optional: pattern 3/2 written
#                                                 in a loop until the forced
#                                                 reset that takes the phone
#                                                 to iOS for `userdata-ios.sh
#                                                 verify`
#   scripts/host/userdata-android.sh cleanup     remove the dm devices, unmount
#
# readonly: finds the Android volume (APFS, mounted read-only), compares the
# test file's hash with the Mac's, reads both files' extents (FIEMAP) and
# compares them with iOS's (F_LOG2PHYS_EXT), maps the test file read-only
# through dm-linear and checks every block's pattern, maps userdata.img
# read-only and runs e2fsck -n on it. write: only after readonly passed in
# this boot with the same table; xd-userdata itself refuses any device but
# the dm device xd-utest, and checks all of it before the first write.
#
# dm-linear cannot sit on nvme0n1p1 directly: the mounted APFS holds the
# partition's exclusive claim and dm's table load fails with EBUSY
# (2026-11-29). The tables therefore point into a loop device over the whole
# partition (read-only for the read-only stages); the loop itself is only
# ever used through the dm device. Same offsets, same size.
#
# Takes the phone lock (.cache/phone.lock) unless XD_LOCK_HELD=1 says the
# caller holds it. Logs: logs/userdata-android-*.log (git-ignored).
set -euo pipefail
cd "$(dirname "$0")/../.."
ADB=${ADB:-.cache/platform-tools-dl/platform-tools/adb}
ST=.cache/userdata
mkdir -p "$ST" logs
LOG=logs/userdata-android-$(date +%Y%m%d-%H%M%S)-${1:-none}.log
exec > >(tee "$LOG") 2>&1
NVME=/dev/block/nvme0n1p1
MNT=/mnt/xd-apfs
DIR=$MNT/android-data
T=/data/local/tmp
XU=$T/xd-userdata
TEST_BLOCKS=65536
die() { echo "ERROR: $*" >&2; exit 1; }
sh_() { "$ADB" shell "$1"; }

LOCK=.cache/phone.lock
if [ -z "${XD_LOCK_HELD:-}" ]; then
  mkdir "$LOCK" 2>/dev/null || die "phone lock busy: $(cat "$LOCK/owner" 2>/dev/null)"
  echo "userdata-android.sh $1 ($(date))" > "$LOCK/owner"
  trap 'rm -rf "$LOCK"' EXIT
fi

prepare() {
  [ -x tools/userdata/xd-userdata ] || tools/userdata/build.sh
  "$ADB" push tools/userdata/xd-userdata $XU >/dev/null
  sh_ "chmod 755 $XU"
  # Find the volume holding android-data/XD-VOLUME, mounted read-only.
  vol=$(sh_ "mkdir -p $MNT
    if [ -f $DIR/XD-VOLUME ]; then grep ' $MNT ' /proc/mounts | grep -o 'vol=[0-9]*'; exit 0; fi
    for v in \$(seq 0 19); do
      mount -t apfs -o ro,vol=\$v $NVME $MNT 2>/dev/null || continue
      if [ -f $DIR/XD-VOLUME ]; then echo vol=\$v; exit 0; fi
      umount $MNT
    done; echo none" | tr -d '\r' | tail -1)
  [ "$vol" != none ] || die "no APFS volume with android-data/XD-VOLUME (run userdata-ios.sh create-volume and stage1 first)"
  echo "Android volume: $vol, mounted read-only at $MNT"
  sh_ "grep ' $MNT ' /proc/mounts; dmesg | grep -i apfs | tail -8"
  sh_ "grep -q ' $MNT apfs ro' /proc/mounts" || die "$MNT is not mounted read-only"
}
table() { # FILE LOOP: the dmctl targets into LOOP, from xd-userdata's checked FIEMAP
  sh_ "$XU fiemap $1 --dev $2 --table" | tr -d '\r'
}
# A loop device over the whole APFS partition; ro or rw. Reuses ours if set up.
part_loop() {
  local l
  l=$(sh_ "losetup -a | grep '($NVME)' | head -1 | cut -d: -f1" | tr -d '\r')
  if [ -n "$l" ]; then
    local ro; ro=$(sh_ "blockdev --getro $l" | tr -d '\r')
    if { [ "$1" = ro ] && [ "$ro" = 1 ]; } || { [ "$1" = rw ] && [ "$ro" = 0 ]; }; then echo "$l"; return; fi
    sh_ "losetup -d $l" >/dev/null || die "cannot detach $l"
  fi
  if [ "$1" = ro ]; then l=$(sh_ "losetup -r -f -s $NVME"); else l=$(sh_ "losetup -f -s $NVME"); fi
  l=$(echo "$l" | tr -d '\r')
  [ "$(sh_ "blockdev --getsize64 $l" | tr -d '\r')" = "$(sh_ "blockdev --getsize64 $NVME" | tr -d '\r')" ] \
    || die "loop $l over $NVME has the wrong size"
  echo "$l"
}
dm_path() { sh_ "dmctl getpath $1" | tr -d '\r' | awk '{print $NF}'; }
compare_extents() { # LINUX-FILE IOS-FILE
  python3 - "$1" "$2" <<'PY'
import sys
def ext(p):
    return [tuple(map(int, l.split()[1:4])) for l in open(p) if l.startswith("EXT ")]
a, b = ext(sys.argv[1]), ext(sys.argv[2])
if not a or not b:
    sys.exit(f"no extents in {sys.argv[1] if not a else sys.argv[2]}")
if a == b:
    print(f"extents identical on Linux and iOS ({len(a)})"); sys.exit(0)
if [(l, n) for l, _, n in a] == [(l, n) for l, _, n in b]:
    d = {pa - pb for (_, pa, _), (_, pb, _) in zip(a, b)}
    if len(d) == 1:
        print(f"extents match with a constant physical offset of {d.pop()} bytes (Linux - iOS): check the origin before trusting it")
        sys.exit(1)
print("EXTENTS DIFFER between Linux and iOS"); sys.exit(1)
PY
}

case "${1:-}" in
selftest)
  # Before any iOS session: the FIEMAP -> dm-linear path on a file that is
  # already there, the read-only vendor.img in preboot. Read-only throughout:
  # a read-only dm device, compared with the file read through apfs.
  [ -x tools/userdata/xd-userdata ] || tools/userdata/build.sh
  "$ADB" push tools/userdata/xd-userdata $XU >/dev/null
  sh_ "chmod 755 $XU; dmctl help 2>&1 | head -20" || true
  F=/mnt/vendor/generic_init/android/android/vendor.img
  sh_ "$XU fiemap $F --dev $NVME" | tr -d '\r' | tee "$ST/selftest-extents.txt"
  grep -q "RESULT: OK" "$ST/selftest-extents.txt" || die "fiemap checks failed on vendor.img"
  lp=$(part_loop ro)
  tt=$(table $F $lp)
  sh_ "dmctl delete xd-selftest 2>/dev/null; dmctl create xd-selftest -ro $tt" || die "dmctl create failed"
  dev=$(dm_path xd-selftest)
  sh_ "blockdev --getro $dev; sha256sum $F $dev; dmctl delete xd-selftest; losetup -d $lp" | tr -d '\r' | tee "$ST/selftest-sha.txt"
  [ "$(awk 'NF==2{print $1}' "$ST/selftest-sha.txt" | sort -u | wc -l | tr -d ' ')" = 1 ] \
    || die "vendor.img and its dm-linear mapping differ"
  echo "SELFTEST PASSED: vendor.img read through dm-linear from its FIEMAP extents equals the file"
  ;;
readonly)
  prepare
  sh_ "dmctl help 2>&1 | head -20" || true
  echo "== test file through APFS"
  mac=$(shasum -a 256 "$ST/pattern-a.img" | cut -d' ' -f1)
  ph=$(sh_ "sha256sum $DIR/userdata-test.img" | cut -d' ' -f1)
  [ "$mac" = "$ph" ] || die "test file read through Linux's apfs differs: Mac $mac, phone $ph (encrypted volume?)"
  echo "test file hash matches through Linux's apfs: $mac"
  echo "== extents"
  sh_ "$XU fiemap $DIR/userdata-test.img --dev $NVME" | tr -d '\r' | tee "$ST/linux-extents-test.txt"
  sh_ "$XU fiemap $DIR/userdata.img --dev $NVME" | tr -d '\r' | tee "$ST/linux-extents-userdata.txt"
  grep -q "RESULT: OK" "$ST/linux-extents-test.txt" || die "fiemap checks failed for the test file"
  grep -q "RESULT: OK" "$ST/linux-extents-userdata.txt" || die "fiemap checks failed for userdata.img"
  compare_extents "$ST/linux-extents-test.txt" "$ST/ios-extents-test-1.txt" || die "test file: Linux and iOS disagree"
  compare_extents "$ST/linux-extents-userdata.txt" "$ST/ios-extents-userdata-1.txt" || die "userdata.img: Linux and iOS disagree"
  echo "== test file through dm-linear, read-only"
  lp=$(part_loop ro)
  tt=$(table $DIR/userdata-test.img $lp)
  sh_ "dmctl delete xd-utest 2>/dev/null; dmctl create xd-utest -ro $tt" || die "dmctl create failed"
  dev=$(dm_path xd-utest)
  sh_ "dmctl table xd-utest; blockdev --getro $dev; $XU check $dev $TEST_BLOCKS 1" | tr -d '\r' | tee "$ST/ro-check.txt"
  sh_ "dmctl delete xd-utest"
  grep -q "RESULT: OK" "$ST/ro-check.txt" || die "pattern A not found through dm-linear: the mapping is wrong"
  echo "== userdata.img through dm-linear, read-only"
  ut=$(table $DIR/userdata.img $lp)
  sh_ "dmctl delete xd-udata-ro 2>/dev/null; dmctl create xd-udata-ro -ro $ut" || die "dmctl create failed"
  udev=$(dm_path xd-udata-ro)
  sh_ "$XU sb $udev; e2fsck -n -f $udev; echo e2fsck exit \$?" | tr -d '\r' | tee "$ST/ro-e2fsck.txt"
  sh_ "dmctl delete xd-udata-ro; losetup -d $lp"
  grep -q "uuid $(cat "$ST/userdata.uuid")" "$ST/ro-e2fsck.txt" || die "userdata.img's ext4 UUID is not the Mac's"
  grep -q "e2fsck exit 0" "$ST/ro-e2fsck.txt" || die "e2fsck -n found problems"
  # Remember the extents this boot verified (the table without the loop's
  # name); `write` insists on the same ones.
  sh_ "echo '${tt//$lp/LOOP}' > $T/xd-utest.table"
  echo "READ-ONLY STAGE PASSED"
  ;;
write)
  prepare
  lp=$(part_loop rw)
  tt=$(table $DIR/userdata-test.img $lp)
  saved=$(sh_ "cat $T/xd-utest.table 2>/dev/null" | tr -d '\r')
  [ -n "$saved" ] && [ "$saved" = "${tt//$lp/LOOP}" ] || die "run readonly first in this boot (no or different verified table)"
  sh_ "dmctl delete xd-utest 2>/dev/null; dmctl create xd-utest $tt" || die "dmctl create failed"
  dev=$(dm_path xd-utest)
  sh_ "$XU write $dev $TEST_BLOCKS 2 --from 1,2" | tr -d '\r'
  sh_ "$XU check $dev $TEST_BLOCKS 2" | tr -d '\r' | tee "$ST/rw-check-dm.txt"
  # The same blocks read back through Linux's apfs, page cache dropped.
  sh_ "sync; echo 3 > /proc/sys/vm/drop_caches; $XU check $DIR/userdata-test.img $TEST_BLOCKS 2" | tr -d '\r' \
    | tee "$ST/rw-check-apfs.txt"
  sh_ "dmctl delete xd-utest; losetup -d $lp"
  grep -q "RESULT: OK" "$ST/rw-check-dm.txt" && grep -q "RESULT: OK" "$ST/rw-check-apfs.txt" \
    || die "pattern 2 check failed"
  echo "WRITE STAGE PASSED on Linux; iOS's own check follows in the next iOS session (userdata-ios.sh verify)"
  ;;
reset-test)
  prepare
  lp=$(part_loop rw)
  tt=$(table $DIR/userdata-test.img $lp)
  saved=$(sh_ "cat $T/xd-utest.table 2>/dev/null" | tr -d '\r')
  [ -n "$saved" ] && [ "$saved" = "${tt//$lp/LOOP}" ] || die "run readonly first in this boot"
  sh_ "dmctl delete xd-utest 2>/dev/null; dmctl create xd-utest $tt" || die "dmctl create failed"
  dev=$(dm_path xd-utest)
  sh_ "setsid nohup $XU write $dev $TEST_BLOCKS 3 --from 2,3 --forever 2 > $T/xd-reset.log 2>&1 &"
  sleep 3
  sh_ "cat $T/xd-reset.log"
  echo "writing in a loop: now the forced reset (the DFU button combo for the iOS session)"
  ;;
cleanup)
  sh_ "pkill -f '[x]d-userdata write' 2>/dev/null; dmctl delete xd-utest 2>/dev/null; dmctl delete xd-udata-ro 2>/dev/null; dmctl delete xd-selftest 2>/dev/null
    for l in \$(losetup -a | grep '($NVME)' | cut -d: -f1); do losetup -d \$l; done
    umount $MNT 2>/dev/null; dmctl list devices; losetup -a | grep nvme || true" || true
  ;;
*)
  sed -n '2,24p' "$0"; exit 1 ;;
esac
