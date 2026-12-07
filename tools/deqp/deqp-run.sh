#!/bin/sh
# Run a dEQP case list on the phone, surviving crashes and GPU hangs:
#
#   sh deqp-run.sh LIST [OUTDIR]       (in the directory with deqp-gles2/3)
#
# deqp-gles2 (deqp-gles3, deqp-egl for a list of dEQP-GLES3, -EGL cases) runs the
# remaining cases; its log (TestResults.qpa) gives each
# finished case's status. A case that began but did not finish crashed the
# process (status Crash). After a render job failed, the kernel refuses that
# process every later job (a client that hung the GPU): the run then stops
# at the case that hung, marks it GpuHang and restarts after it. Results go
# to OUTDIR/results.txt as "case status" lines, every round's log to
# OUTDIR/all.qpa. DEQP_CONFIG names another
# EGL config (rgba8888d24s8ms4: 4x multisampled default framebuffer).
set -u
LIST=$1; OUT=${2:-/tmp/deqp-out}
mkdir -p "$OUT"; : > "$OUT/results.txt"; : > "$OUT/all.qpa"
cp "$LIST" "$OUT/remaining.txt"
export LD_LIBRARY_PATH=${LD_LIBRARY_PATH:-/tmp/gl}
# under Android (scripts/host/gl-android.sh) musl's loader runs the program:
# LOADER="./ld-musl-aarch64.so.1 --library-path DIR"; empty on phase 1
LOADER=${LOADER:-}
# the suite the list's cases belong to
DEQP=./deqp-gles2
grep -q '^dEQP-GLES3\.' "$LIST" && DEQP=./deqp-gles3
grep -q '^dEQP-EGL\.' "$LIST" && DEQP=./deqp-egl
# deqp opens libEGL.so and libGLESv2.so by these names
for l in libEGL.so.1 libGLESv2.so.2; do
  [ -e "${l%.*}" ] || ln -s "$l" "${l%.*}"
done
round=0
while [ -s "$OUT/remaining.txt" ]; do
  round=$((round + 1))
  rm -f "$OUT/log.qpa"
  # stderr through a watcher: the first failed render job ends the process
  $LOADER $DEQP --deqp-caselist-file="$OUT/remaining.txt" --deqp-log-filename="$OUT/log.qpa" \
    --deqp-surface-type=pbuffer --deqp-gl-config-name=${DEQP_CONFIG:-rgba8888d24s8ms0} \
    --deqp-surface-width=256 --deqp-surface-height=256 --deqp-visibility=hidden \
    --deqp-log-images=disable --deqp-log-shader-sources=disable --deqp-log-flush=enable \
    > "$OUT/stdout.txt" 2> "$OUT/stderr.txt" &
  pid=$!
  hung=0
  while kill -0 $pid 2>/dev/null; do
    if grep -q 'render job failed\|compute job failed' "$OUT/stderr.txt" 2>/dev/null; then
      kill -9 $pid 2>/dev/null; hung=1; break
    fi
    sleep 1
  done
  wait $pid 2>/dev/null
  # finished cases, then the one left open (crash or hang)
  awk -v hung=$hung '
    /^#beginTestCaseResult / { cur = $2; next }
    /^#endTestCaseResult/ { if (cur != "") print cur, st; cur = ""; st = ""; next }
    /^#terminateTestCaseResult / { if (cur != "") print cur, $2; cur = ""; st = ""; next }
    /<Result StatusCode="/ { s = $0; sub(/.*StatusCode="/, "", s); sub(/".*/, "", s); st = s }
    END { if (cur != "") print cur, (hung ? "GpuHang" : "Crash") }
  ' "$OUT/log.qpa" 2>/dev/null > "$OUT/round.txt"
  if [ ! -s "$OUT/round.txt" ]; then
    # dEQP's framework itself failed (no platform support, no EGL display):
    # every further launch would fail the same way, one "Crash" per case
    if grep -q 'FATAL ERROR' "$OUT/stdout.txt" "$OUT/stderr.txt" 2>/dev/null; then
      echo "dEQP failed before any case ran:" >&2
      grep -h 'FATAL ERROR' "$OUT/stdout.txt" "$OUT/stderr.txt" | head -3 >&2
      exit 2
    fi
    # nothing ran: the first remaining case kills the process at once
    head -1 "$OUT/remaining.txt" | awk -v hung=$hung '{ print $1, (hung ? "GpuHang" : "Crash") }' > "$OUT/round.txt"
  fi
  cat "$OUT/round.txt" >> "$OUT/results.txt"
  # every round's log: log.qpa holds only the last one
  cat "$OUT/log.qpa" >> "$OUT/all.qpa" 2>/dev/null
  awk 'NR == FNR { done[$1] = 1; next } !($1 in done)' "$OUT/round.txt" "$OUT/remaining.txt" > "$OUT/rem.new"
  mv "$OUT/rem.new" "$OUT/remaining.txt"
  echo "round $round: $(wc -l < "$OUT/round.txt") cases, $(wc -l < "$OUT/remaining.txt") left"
done
echo "== $(wc -l < "$OUT/results.txt") cases"
awk '{ n[$2]++ } END { for (s in n) print s, n[s] }' "$OUT/results.txt" | sort
