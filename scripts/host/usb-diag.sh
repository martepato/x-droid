#!/bin/bash
# Collects the Mac's view of the phone's USB device into logs/, to find out
# why the USB link resets every ~10 s. Run it on macOS while the phone is
# sitting in the Linux ramdisk with the cable connected.

set -u

# ----------------------------------------------------------------------------
# Settings
# ----------------------------------------------------------------------------
LOG_WINDOW="3m"        # how far back to read the macOS kernel log
PHONE_NET="172.16.42"  # address prefix the ramdisk hands out
# ----------------------------------------------------------------------------

REPO_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$REPO_DIR/logs/usbdiag-$(date +%Y%m%d-%H%M%S).txt"
mkdir -p "$REPO_DIR/logs"

section() { printf '\n######## %s\n' "$*"; }

{
  section "macOS version"
  sw_vers

  section "USB device tree (names only)"
  ioreg -p IOUSB -w0

  section "USB devices (system_profiler)"
  system_profiler SPUSBDataType 2>/dev/null || system_profiler SPUSBHostDataType 2>/dev/null

  section "network interfaces"
  ifconfig -a
  section "hardware ports"
  networksetup -listallhardwareports
  section "route to the phone"
  route -n get "$PHONE_NET.1" 2>&1

  section "kernel log, last $LOG_WINDOW, USB related"
  log show --last "$LOG_WINDOW" --style compact \
    --predicate 'process == "kernel" AND (eventMessage CONTAINS[c] "usb" OR eventMessage CONTAINS[c] "ncm" OR eventMessage CONTAINS[c] "cdc" OR eventMessage CONTAINS[c] "ecm")' 2>&1 | tail -400
} > "$OUT" 2>&1

echo "Wrote $OUT"
