#!/bin/sh
# GPU hang recovery check on the phone (docs/GPU-DRIVER.md K4n): one client
# hangs the GPU on purpose while others keep drawing.
#
#   sh gpu-hang-test.sh [ROUNDS]
#
# Run it in the directory that holds gles-test and the GL stack (Android:
# scripts/host/gl-android.sh -- 'sh gpu-hang-test.sh 3', which sets LOADER),
# as root, for dmesg. Each round:
#  - a bystander runs `gles-test suite` in a loop in the background;
#  - the guilty client runs `XD_DEBUG_HANG=1 gles-test suite`. Mesa then
#    leaves its depth pages unmapped (Mesa 0048), so its first depth-tested
#    pass faults in the GPU MMU and never completes. That is bounded: the
#    kernel fails the job on the fault (or after apple_job_timeout_ms),
#    restarts the firmware, and refuses that client from then on (-EIO);
#  - a fresh client must then pass the suite.
# Reported per round: how long the guilty client took, the bystander's
# suites during the round (all must pass), whether SurfaceFlinger kept its
# pid, and the kernel's lines about the hang. Stops when the battery is
# above 47 C.
set -u
ROUNDS=${1:-1}
LOADER=${LOADER:-}
TEMP=/sys/class/power_supply/macsmc-battery/temp
suite() { $LOADER ./gles-test suite 2>&1 | grep -q 'all identical to the reference'; }
now_ms() { awk '{ printf "%d", $1 * 1000 }' /proc/uptime; }
fails=0
r=0
while [ $r -lt "$ROUNDS" ]; do
  r=$((r + 1))
  t=$(cat $TEMP 2>/dev/null || echo 0)
  if [ "$t" -gt 470 ]; then echo "battery at $t (> 470): stopping"; break; fi
  sf0=$(pidof surfaceflinger)
  mark="gpu-hang-test round $r $$"
  echo "$mark" > /dev/kmsg
  rm -f by.stop by.log
  ( while [ ! -e by.stop ]; do
      if suite; then echo pass; else echo FAIL; fi
    done > by.log ) &
  by=$!
  sleep 2
  t0=$(now_ms)
  XD_DEBUG_HANG=1 $LOADER ./gles-test suite > guilty.log 2>&1
  t1=$(now_ms)
  sleep 3
  touch by.stop
  wait $by
  if suite; then fresh=pass; else fresh=FAIL; fi
  sf1=$(pidof surfaceflinger)
  np=$(grep -c pass by.log); nf=$(grep -c FAIL by.log)
  echo "round $r: guilty client $((t1 - t0)) ms ($(grep -c 'identical\|as expected' guilty.log) checks passed);" \
       "bystander $np passed, $nf failed; fresh client $fresh;" \
       "surfaceflinger $sf0 -> $sf1"
  dmesg | sed -n "/$mark/,\$p" | grep -E 'did not complete|GPU MMU|restart|stopped|firmware crashed|waited for' | sed 's/^/  kernel: /'
  { [ "$nf" -eq 0 ] && [ "$fresh" = pass ] && [ "$sf0" = "$sf1" ]; } || fails=$((fails + 1))
done
echo "== $r rounds, $fails failed"
[ $fails -eq 0 ]
