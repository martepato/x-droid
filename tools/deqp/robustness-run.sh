#!/bin/bash
# The GPU robustness checks in one go, from the Mac, on Android over adb
# (docs/GPU-DRIVER.md K4n):
#
#   tools/deqp/robustness-run.sh [OUTDIR]     (default logs/robustness-DATE)
#
#  1. hang recovery: tools/deqp/gpu-hang-test.sh, 2 rounds (a guilty client
#     next to a bystander; expected: one firmware restart per guilty client,
#     then -EIO, the bystander and SurfaceFlinger unaffected);
#  2. dEQP-EGL: the AOSP egl-main list through tools/deqp/deqp-run.sh;
#  3. multi-client stress: dEQP-GLES3's main list in the background while
#     Settings and the launcher are opened in turn; dumpsys gpu,
#     SurfaceFlinger and gfxinfo (janky frames) read before and after,
#     SurfaceFlinger's pid and the kernel's GPU errors compared.
# Takes the phone lock (.cache/phone.lock) or stops if it is held; stops the
# load when the battery is above 47 C; turns the display off at the end.
# Needs the GL stack and dEQP built (scripts/host/build-mesa-phone.sh gl,
# scripts/host/build-deqp-phone.sh). Logs hold device identifiers: they
# stay in logs/, which is not committed.
set -uo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:-logs/robustness-$(date +%Y%m%d-%H%M%S)}
ADB=${ADB:-.cache/platform-tools-dl/platform-tools/adb}
LOCK=.cache/phone.lock
D=/data/local/tmp/gl
mkdir -p "$OUT"
mkdir "$LOCK" 2>/dev/null || { echo "phone lock held: $(cat $LOCK/owner 2>/dev/null)" >&2; exit 1; }
echo "ROBUSTNESS: tools/deqp/robustness-run.sh" > "$LOCK/owner"
trap 'rm -rf "$LOCK"' EXIT
sh_() { "$ADB" shell "$@"; }
gl() { sh_ "cd $D && export LOADER='./ld-musl-aarch64.so.1 --library-path $D' && $*"; }
temp() { sh_ cat /sys/class/power_supply/macsmc-battery/temp | tr -d '\r'; }

echo "== push"
XD_GL_FILES=".cache/deqp/deqp.tar.gz .cache/mesa-lineage/build-gl/gles-test tools/deqp/gpu-hang-test.sh" \
  scripts/host/gl-android.sh -- 'tar xzf deqp.tar.gz' || exit 1
sh_ 'uname -a; lsmod | grep -E "pvr|powervr"' | tee "$OUT/phone.txt"

echo "== 1. hang recovery"
gl 'sh gpu-hang-test.sh 2' 2>&1 | tee "$OUT/hang.txt"

echo "== 2. dEQP-EGL"
gl 'rm -rf /data/local/tmp/dq-egl; sh deqp-run.sh egl-main.txt /data/local/tmp/dq-egl; echo "deqp-run exit $?"' 2>&1 |
  tail -15 | tee "$OUT/egl.txt"
grep -q 'deqp-run exit 0' "$OUT/egl.txt" || echo "EGL: dEQP did not run through (egl.txt); the results below are partial"
"$ADB" pull /data/local/tmp/dq-egl/results.txt "$OUT/egl-results.txt" >/dev/null
grep -v -E ' (Pass|NotSupported|CompatibilityWarning|QualityWarning)$' "$OUT/egl-results.txt" > "$OUT/egl-failures.txt"
echo "EGL: $(wc -l < "$OUT/egl-failures.txt") cases not passed (egl-failures.txt)"

echo "== 3. multi-client stress"
sf0=$(sh_ pidof surfaceflinger | tr -d '\r')
sh_ 'dumpsys gpu; dumpsys SurfaceFlinger | head -60' > "$OUT/before.txt" 2>&1
sh_ "echo robustness-stress > /dev/kmsg"
gl 'nohup sh deqp-run.sh gles3-main.txt /data/local/tmp/dq-stress > /data/local/tmp/stress.log 2>&1 &'
for i in $(seq 1 10); do
  t=$(temp)
  [ "${t:-0}" -gt 470 ] && { echo "battery at $t: stopping the load"; break; }
  sh_ 'input keyevent 224; am start -W -a android.settings.SETTINGS >/dev/null; sleep 6; input keyevent 3; sleep 6'
  echo "  step $i: battery $t, sf $(sh_ pidof surfaceflinger | tr -d '\r')"
done | tee "$OUT/stress.txt"
# [d]: the pattern must not match the shell running pkill itself
sh_ 'pkill -f "[d]eqp-run.sh"; pkill -f "[d]eqp-gles3"'; sleep 2
sf1=$(sh_ pidof surfaceflinger | tr -d '\r')
sh_ 'dumpsys gpu; dumpsys SurfaceFlinger | head -60; dumpsys gfxinfo com.android.settings | grep -E "Total frames|Janky"; dumpsys gfxinfo com.android.launcher3 | grep -E "Total frames|Janky"' > "$OUT/after.txt" 2>&1
sh_ 'dmesg | sed -n "/robustness-stress/,\$p" | grep -E "powervr|pvr|GFX|GPU" | grep -v "performance state"' > "$OUT/stress-kernel.txt"
sh_ 'tail -3 /data/local/tmp/stress.log; wc -l < /data/local/tmp/dq-stress/results.txt' >> "$OUT/stress.txt"
echo "SurfaceFlinger $sf0 -> $sf1; kernel GPU lines during the stress: $(wc -l < "$OUT/stress-kernel.txt")" | tee -a "$OUT/stress.txt"
grep -E 'Total frames|Janky' "$OUT/after.txt"
sh_ 'input keyevent 223'
echo "== results in $OUT"
