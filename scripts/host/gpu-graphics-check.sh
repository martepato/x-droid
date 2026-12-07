#!/bin/bash
# Render each GPU-lab draw mode twice on the phone, with Apple's compiled
# shaders and with x-droid's compiler's (XD_DRAW_OURS=1, everything else
# identical), fetch both 64x64 BGRA8 render targets and compare them byte
# for byte. docs/MESA-G10.md "Checking on the phone".
#
#   scripts/host/gpu-graphics-check.sh [MODE...]   plain colour texture cube (default: all)
#
# Needs the GPU lab (phase 1 kernel with xdroid_gfx_kf.enable=1 cma=160M,
# console agent) and scripts/host/build-lab-shaders.sh run once.
set -uo pipefail
cd "$(dirname "$0")/../.."
OUT=logs/gfx-check-$(date +%Y%m%d-%H%M%S)
mkdir -p "$OUT"
modes=("$@")
[ ${#modes[@]} -gt 0 ] || modes=(plain colour texture cube)
PBE_HEAP=0x1b4000      # gpu-lab.py PBE_HEAP: the 64x64 render target (16 KiB BGRA8)
common=(XD_DRAW_VERTS=1 XD_TA_DRAW=1 XD_3D_BG=clear XD_3D_CLEAR=0,0,0,1 XD_SCREEN=0)
pass=0; fail=0
for m in "${modes[@]}"; do
  case $m in
    plain)   env_m=(XD_DRAW_COLOR=1,0.06,0.94,1) ;;
    colour)  env_m=(XD_DRAW_VARY=1) ;;
    texture) env_m=(XD_DRAW_TEX=1) ;;
    cube)    env_m=(XD_DRAW_CUBE=1 XD_PPP_CULL=1) ;;
    *) echo "unknown mode $m"; exit 1 ;;
  esac
  for who in apple ours; do
    extra=(); [ $who = ours ] && extra=(XD_DRAW_OURS=1)
    env "${common[@]}" "${env_m[@]}" ${extra[@]+"${extra[@]}"} \
      python3 scripts/host/gpu-lab.py try --job ta3d --settle 3 > "$OUT/$m-$who.log" 2>&1
    env "${common[@]}" "${env_m[@]}" ${extra[@]+"${extra[@]}"} \
      python3 scripts/host/gpu-lab.py fetch heap $PBE_HEAP 0x4000 "$OUT/$m-$who.rt" >> "$OUT/$m-$who.log" 2>&1
  done
  verdict=$(python3 - "$OUT/$m-apple.rt" "$OUT/$m-ours.rt" <<'PY'
import sys
a, o = (open(f, "rb").read() if __import__("os").path.exists(f) else b"" for f in sys.argv[1:3])
if len(a) != 0x4000 or len(o) != 0x4000:
    print("NO RESULT (render target not fetched: %d / %d bytes)" % (len(a), len(o)))
    sys.exit()
px = lambda d: [d[i:i + 4] for i in range(0, len(d), 4)]
clear = max(set(px(a)), key=px(a).count)
drawn = sum(p != clear for p in px(a))
diff = sum(x != y for x, y in zip(px(a), px(o)))
if drawn == 0:
    print("NOTHING DRAWN by Apple's shaders (check the lab)")
elif diff == 0:
    print("IDENTICAL (%d of 4096 pixels drawn)" % drawn)
else:
    print("DIFFERS in %d of 4096 pixels (%d drawn by Apple's)" % (diff, drawn))
PY
)
  echo "$m: $verdict"
  case "$verdict" in IDENTICAL*) pass=$((pass + 1));; *) fail=$((fail + 1));; esac
done
echo "== $pass identical, $fail not (logs and render targets in $OUT)"
