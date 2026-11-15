#!/bin/bash
# Opens (or re-opens) the DCSD serial console to the phone and logs the
# session into logs/. Use it when the shell that boot.sh opened was closed or
# lost; the phone keeps running and does not need a reboot.
#
# Leave with Ctrl-A, K, Y. Written for the stock macOS bash 3.2.

set -u

# ----------------------------------------------------------------------------
# Settings
# ----------------------------------------------------------------------------
SERIAL_DEV=""          # empty = first /dev/cu.usbserial-* found
SERIAL_BAUD=115200
# ----------------------------------------------------------------------------

REPO_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
LOG_DIR="$REPO_DIR/logs"

die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

[ "$(uname -s)" = "Darwin" ] || die "this script runs on macOS"

if [ -z "$SERIAL_DEV" ]; then
  for d in /dev/cu.usbserial-*; do
    [ -e "$d" ] && { SERIAL_DEV="$d"; break; }
  done
fi
[ -n "$SERIAL_DEV" ] && [ -e "$SERIAL_DEV" ] \
  || die "no /dev/cu.usbserial-* device found; plug in the DCSD cable or set SERIAL_DEV"

# Only one program can hold the port. A screen session left over from boot.sh
# or an earlier run would make this one fail with "device busy".
if screen -ls 2>/dev/null | grep -q '(Detached)'; then
  echo "A detached screen session exists:"
  screen -ls | grep '(Detached)'
  echo "Reattaching to it. To drop it instead: screen -X quit"
  exec screen -r
fi
if screen -ls 2>/dev/null | grep -q '(Attached)'; then
  screen -ls | grep '(Attached)'
  die "a screen session is already open in another window; close it there (Ctrl-A, K, Y) first"
fi

mkdir -p "$LOG_DIR"
STAMP="$(date +%Y%m%d-%H%M%S)"
echo "Opening $SERIAL_DEV at $SERIAL_BAUD. Press Enter for a prompt; leave with Ctrl-A, K, Y."
# screen -L logs into the current directory as screenlog.0.
( cd "$LOG_DIR" && screen -L "$SERIAL_DEV" "$SERIAL_BAUD" )
if [ -f "$LOG_DIR/screenlog.0" ]; then
  mv "$LOG_DIR/screenlog.0" "$LOG_DIR/shell-$STAMP-reattach.log"
  echo "Shell log: $LOG_DIR/shell-$STAMP-reattach.log"
fi
