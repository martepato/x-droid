#!/bin/bash
# Run tools/re/g10test.py's kernels, compiled by x-droid's compiler, on the
# phone's GPU (gpu-lab.py try --job xdtest) and compare each output with the
# emulator's. Needs the GPU lab (gpu-lab.py: phase 1 kernel with
# xdroid_gfx_kf.enable=1 cma=160M, console agent). docs/MESA-G10.md, stage 2.
#
#   scripts/host/gpu-xdtests.sh              all tests
#   scripts/host/gpu-xdtests.sh t_fma loop   these
#   XD_TEST_APPLE=1 scripts/host/gpu-xdtests.sh ...   Apple's binaries instead
set -uo pipefail
cd "$(dirname "$0")/../.."
tests=("$@")
[ ${#tests[@]} -gt 0 ] || read -r -a tests <<< "$(python3 tools/re/g10test.py --names)"
pass=0; fail=0
for t in "${tests[@]}"; do
  line=$(XD_TEST=$t python3 scripts/host/gpu-lab.py try --job xdtest 2>&1 | grep -E '^xdtest |ERROR|crashed' | tail -1)
  echo "$t: ${line:-no result}"
  case "$line" in
    *"MATCHES THE EMULATOR"*) pass=$((pass + 1));;
    *"no answer from the phone"*|*"no console server"*)
      left=("${tests[@]:$((pass + fail))}")
      echo "== the phone stopped answering at $t; $pass matched, $fail did not before it"
      echo "== rerun the rest: scripts/host/gpu-xdtests.sh ${left[*]}"
      exit 1;;
    *) fail=$((fail + 1));;
  esac
done
echo "== $pass match, $fail do not"
