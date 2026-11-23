#!/bin/bash
# One phone session that checks x-droid's A11 compiler on the GPU before the
# driver work (docs/MESA-G10.md "Checking on the phone").
#
#   scripts/host/phone-session.sh prepare   offline, no phone: build the
#                                           compiler and the lab shaders, run
#                                           every offline check, build the boot
#                                           payload with the lab's arguments
#   scripts/host/phone-session.sh run       the phone booted into the lab
#                                           (CONSOLE=agent scripts/host/boot.sh):
#                                           86 kernels on the GPU, then the
#                                           4 render comparisons; a report in
#                                           logs/phone-session-*.txt
set -uo pipefail
cd "$(dirname "$0")/../.."
LAB_ARGS="earlycon console=tty0 console=ttySAC0,115200 loglevel=7 pd_ignore_unused \
xdroid_gfx_kf.enable=1 xdroid_gfx_kf.fender_state=1 apple_rtkit.dyndbg=+p cma=160M nr_cpus=1"

step() { printf '\n==> %s\n' "$*"; }
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

case "${1:-}" in
prepare)
  step "Compiler (xd_compile) and the lab's shaders"
  PATH="$PWD/.cache/mesa/venv/bin:/opt/homebrew/opt/llvm/bin:$PATH" \
    ninja -C .cache/mesa-lineage/build src/xdroid/compiler/xd_compile >/dev/null || die "xd_compile build"
  scripts/host/build-lab-shaders.sh || die "lab shaders"
  step "Offline checks: compute kernels against Apple's (emulator)"
  python3 tools/re/g10test.py | tail -1
  step "Offline checks: render pipelines against Apple's (emulator)"
  python3 tools/re/g10gfx.py | tail -1
  step "Offline checks: the lab jobs (memory image, page tables, data)"
  python3 scripts/host/gpu-lab-verify.py xdtest | tail -1 || die "xdtest jobs"
  python3 scripts/host/gpu-lab-verify.py gfx | tail -1 || die "graphics jobs"
  step "Boot payload with the lab's arguments"
  python3 scripts/host/build-payload.py --bootargs "$LAB_ARGS" | grep -E "payload|bootargs"
  echo
  echo "Ready. On the phone day: start CONSOLE=agent scripts/host/boot.sh (DFU), then"
  echo "  scripts/host/phone-session.sh run"
  ;;
run)
  REPORT=logs/phone-session-$(date +%Y%m%d-%H%M%S).txt
  mkdir -p logs
  step "Is the lab there?"
  python3 scripts/host/console.py run "cat /proc/cmdline; ls /sys/kernel/debug/gfx-kf/heap" \
    | tee -a "$REPORT" | grep -q "gfx-kf/heap" \
    || die "no GPU lab (boot with: CONSOLE=agent scripts/host/boot.sh; the payload from 'prepare')"
  step "Compute: 86 kernels on the GPU against the emulator (about 45 minutes)"
  scripts/host/gpu-xdtests.sh 2>&1 | tee -a "$REPORT"
  step "Graphics: Apple's shaders against ours, rendered (about 10 minutes)"
  scripts/host/gpu-graphics-check.sh 2>&1 | tee -a "$REPORT"
  step "Summary"
  grep -E "^== " "$REPORT"
  echo "Report: $REPORT"
  ;;
*)
  sed -n '2,15p' "$0"
  exit 1
  ;;
esac
