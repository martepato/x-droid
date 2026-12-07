#!/bin/sh
# Run Skia's GMs through DM on the phone, GPU (gles) and CPU (8888), and
# carry on after crashes and GPU hangs (the kernel refuses a process every
# job after one of its jobs hung, docs/GPU-DRIVER.md K4k):
#
#   sh dm-run.sh OUTDIR        (in the directory with dm and resources/)
#
# The CPU images are drawn once. The GPU run is repeated until DM finishes:
# each round leaves out the GMs already drawn and the culprits so far; a
# hang ("render job failed: -110") or a crash ends the round, and the GM
# that had started last becomes a culprit. OUTDIR/culprits.txt lists them
# ("name hang|crash"); compare the images with tools/skia/dm-compare.py.
# DM_MATCH="^a$ ^b$ ..." limits the GPU run to those GMs.
set -u
OUT=$1
mkdir -p "$OUT"
: >> "$OUT/culprits.txt"
export EGL_PLATFORM=surfaceless LD_LIBRARY_PATH=${LD_LIBRARY_PATH:-/tmp/gl}
DM="./dm --src gm --resourcePath resources --writePath $OUT --verbose"

if [ ! -d "$OUT/8888/gm" ]; then
  $DM --config 8888 > "$OUT/cpu.log" 2>&1
  echo "cpu: $(ls "$OUT/8888/gm" | wc -l) images"
fi
round=0
while :; do
  round=$((round + 1))
  # the exclusions: drawn GMs and culprits
  ex=$( (ls "$OUT/gles/gm" 2>/dev/null | sed 's/\.png$//'; cut -d' ' -f1 "$OUT/culprits.txt") |
        sed 's/^/~^/; s/$/$/' | tr '\n' ' ')
  log="$OUT/gpu-$round.log"
  $DM --config gles --match ${DM_MATCH:-} $ex > "$log" 2>&1 &
  pid=$!
  why=""
  while kill -0 $pid 2>/dev/null; do
    if grep -q 'render job failed: -110' "$log" 2>/dev/null; then
      kill -9 $pid 2>/dev/null; why=hang; break
    fi
    sleep 2
  done
  wait $pid 2>/dev/null
  if [ -z "$why" ] && grep -q 'Finished!' "$log"; then
    echo "round $round: finished, $(ls "$OUT/gles/gm" | wc -l) images"
    break
  fi
  [ -z "$why" ] && why=crash
  c=$(grep 'start gles gm' "$log" | tail -1 | awk '{print $NF}')
  if [ -z "$c" ]; then
    echo "round $round: $why with no GM started; stopping"; break
  fi
  echo "$c $why" >> "$OUT/culprits.txt"
  echo "round $round: $why in $c, $(ls "$OUT/gles/gm" 2>/dev/null | wc -l) images so far"
  sleep 2
done
grep -h 'MESA: error\|^xd:' "$OUT"/gpu-*.log 2>/dev/null | sort | uniq -c | sort -rn | head
cat "$OUT/culprits.txt"
