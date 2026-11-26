#!/bin/bash
# Boots a payload on the iPhone X from macOS and records the DCSD serial
# output into logs/.
#
#   checkm8 (palera1n) -> pongoOS -> m1n1 -> Linux + test ramdisk, or Android
#
# Nothing is written to the phone: everything is loaded into RAM over USB and
# a reboot returns to iOS. Written for the stock macOS bash 3.2.

set -u

# ----------------------------------------------------------------------------
# Settings
# ----------------------------------------------------------------------------
# MODE and CONSOLE can also be set from the environment, e.g.
#   MODE=linux CONSOLE=agent scripts/host/boot.sh
MODE="${MODE:-linux}"  # "m1n1"  = boot m1n1 only (first smoke test)
                       # "linux" = boot m1n1 + kernel + ramdisk
                       # "linux-nofw" = same, without files from firmware/
                       # "android" = Android from out/android/ (needs the
                       #   system images on the phone, docs/ANDROID-BUILD.md)
                       # "android-recovery" = Android recovery
                       # "android-test" = the build's payload with extra m1n1
                       #   variables (scripts/host/payload-test.sh)
CONSOLE="${CONSOLE:-screen}"
                       # "screen" = open an interactive serial shell at the end
                       # "agent"  = hand the serial port to scripts/host/console.py,
                       #   which logs the whole boot and lets scripts (and Claude)
                       #   run commands on the phone: console.py run "<cmd>"
BOARD="d221"
SERIAL_DEV=""          # empty = first /dev/cu.usbserial-* found
SERIAL_BAUD=115200
# palera1n 2.x command-line binary (the version the Hoolock guide targets).
# A path relative to the repo root, an absolute path, or a name on PATH.
PALERA1N=".cache/bin/palera1n"
# -l rootless, -p stop in the pongoOS shell; -k (added below) = our Pongo.bin
PALERA1N_ARGS="-lp"
USE_SUDO=0             # 1 = run palera1n and pongoterm through sudo
PONGO_SETTLE_SECS=4    # wait between pongoOS coming up and sending the payload
# ----------------------------------------------------------------------------

REPO_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
OUT_DIR="$REPO_DIR/out"
LOG_DIR="$REPO_DIR/logs"
CACHE_DIR="$REPO_DIR/.cache"
. "$REPO_DIR/pins.env"
[ -x "$REPO_DIR/$PALERA1N" ] && PALERA1N="$REPO_DIR/$PALERA1N"

die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
step() { printf '\n==> %s\n' "$*"; }

[ "$(uname -s)" = "Darwin" ] || die "this script runs on macOS"

case "$MODE" in
  m1n1)  PAYLOAD="$OUT_DIR/m1n1.bin" ;;
  linux) PAYLOAD="$OUT_DIR/m1n1-linux-$BOARD.bin" ;;
  linux-nofw) PAYLOAD="$OUT_DIR/m1n1-linux-$BOARD-nofw.bin" ;;
  android) PAYLOAD="$OUT_DIR/android/m1n1-android-$BOARD.bin" ;;
  android-recovery) PAYLOAD="$OUT_DIR/android/m1n1-android-recovery-$BOARD.bin" ;;
  # scripts/host/payload-test.sh: the build's payload with extra m1n1 variables
  android-test) PAYLOAD="$OUT_DIR/android/m1n1-android-$BOARD-test.bin" ;;
  *)     die "MODE must be m1n1, linux, linux-nofw, android, android-recovery or android-test" ;;
esac
case "$CONSOLE" in
  screen|agent) ;;
  *) die "CONSOLE must be screen or agent" ;;
esac
CONSOLE_PY="$REPO_DIR/scripts/host/console.py"
PONGO="$OUT_DIR/Pongo.bin"

SUDO=""
[ "$USE_SUDO" = 1 ] && SUDO="sudo"

# --- 1. artifacts ------------------------------------------------------------
step "Checking artifacts"
[ -f "$PAYLOAD" ] || die "missing $PAYLOAD (run the build first)"
[ -f "$PONGO" ]   || die "missing $PONGO"
case "$MODE" in
  android*)
    # Android builds are not bit-reproducible, so their checksums are not in
    # git: out/android/SHA256SUMS comes from the build machine with the files.
    # Only the payload is needed here; the system images go onto the phone.
    echo "$PONGO_SHA256  $PONGO" | shasum -a 256 -c - || die "Pongo.bin does not match the pin"
    sums=SHA256SUMS
    [ "$MODE" = android-test ] && sums=SHA256SUMS.test
    ( cd "$OUT_DIR/android" && grep " $(basename "$PAYLOAD")\$" "$sums" | shasum -a 256 -c - ) \
      || die "$(basename "$PAYLOAD") does not match out/android/$sums"
    ;;
  *)
    ( cd "$OUT_DIR" && shasum -a 256 -c SHA256SUMS ) || die "out/ does not match SHA256SUMS"
    ;;
esac

# --- 2. host tools -----------------------------------------------------------
step "Checking host tools"
command -v "$PALERA1N" >/dev/null 2>&1 \
  || die "palera1n not found at $PALERA1N (set PALERA1N at the top of this script)"

PONGOTERM="$CACHE_DIR/bin/pongoterm"
if [ ! -x "$PONGOTERM" ]; then
  # pongoterm is the small USB client for the pongoOS shell. Compiled from the
  # pinned pongoOS source so we know exactly what talks to the phone.
  command -v clang >/dev/null 2>&1 || die "clang not found. Run: xcode-select --install"
  src="$CACHE_DIR/pongoOS"
  if [ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" != "$PONGOOS_COMMIT" ]; then
    mkdir -p "$src"
    git -C "$src" init -q
    git -C "$src" remote remove origin 2>/dev/null
    git -C "$src" remote add origin "$PONGOOS_REPO"
    git -C "$src" fetch -q --depth 1 origin "$PONGOOS_COMMIT" || die "cannot fetch pongoOS"
    git -C "$src" checkout -q --detach FETCH_HEAD
  fi
  mkdir -p "$CACHE_DIR/bin"
  clang -Os -x objective-c -framework IOKit -framework CoreFoundation \
    "$src/scripts/pongoterm.c" -lobjc -framework Foundation \
    -mmacosx-version-min=10.8 -o "$PONGOTERM" || die "building pongoterm failed"
  echo "built $PONGOTERM"
fi

# --- 3. serial capture -------------------------------------------------------
mkdir -p "$LOG_DIR"
STAMP="$(date +%Y%m%d-%H%M%S)"
SERIAL_LOG="$LOG_DIR/serial-$STAMP-$MODE.log"
CAT_PID=""

if [ -z "$SERIAL_DEV" ]; then
  for d in /dev/cu.usbserial-*; do
    [ -e "$d" ] && { SERIAL_DEV="$d"; break; }
  done
fi

# A console server left over from an earlier boot holds the port.
python3 "$CONSOLE_PY" stop >/dev/null 2>&1

if [ "$CONSOLE" = agent ] && [ -n "$SERIAL_DEV" ] && [ -e "$SERIAL_DEV" ]; then
  step "Handing $SERIAL_DEV to console.py (logs the whole boot)"
  python3 "$CONSOLE_PY" serve --detach --device "$SERIAL_DEV" --baud "$SERIAL_BAUD" \
    --tag "$MODE" || die "console.py could not take the serial port"
  SERIAL_LOG="$(python3 -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "$CACHE_DIR/console.log")"
elif [ -n "$SERIAL_DEV" ] && [ -e "$SERIAL_DEV" ]; then
  step "Capturing serial from $SERIAL_DEV at $SERIAL_BAUD into $SERIAL_LOG"
  # Hold the port open on fd 3 first: macOS resets the line settings when the
  # last handle closes, so stty has to run while something keeps it open.
  exec 3<"$SERIAL_DEV" || die "cannot open $SERIAL_DEV"
  stty -f "$SERIAL_DEV" "$SERIAL_BAUD" cs8 -cstopb -parenb -crtscts clocal raw -echo \
    || die "stty failed on $SERIAL_DEV"
  cat <&3 >> "$SERIAL_LOG" &
  CAT_PID=$!
else
  echo "WARNING: no /dev/cu.usbserial-* device found, continuing without serial log."
  echo "         Plug the DCSD cable's USB side in, or set SERIAL_DEV."
  : > "$SERIAL_LOG"
fi

cleanup() {
  [ -n "$CAT_PID" ] && kill "$CAT_PID" 2>/dev/null
  printf '\nSerial log: %s\n' "$SERIAL_LOG"
}
trap cleanup EXIT

# --- 4. checkm8 + pongoOS ----------------------------------------------------
step "Booting pongoOS (follow the DFU prompts on screen)"
echo "If it sits at 'Booting pongoOS...' while the phone already shows pongoOS,"
echo "press Ctrl-C once; the script carries on."
# Ctrl-C reaches palera1n too; the empty trap only keeps this script alive.
trap 'echo' INT
# -k makes palera1n upload our pinned Pongo.bin instead of its built-in one.
# shellcheck disable=SC2086
HOST_LOG="$LOG_DIR/host-$STAMP-$MODE.log"
# The passcode check concerns jailbreaking iOS, which we are not doing.
$SUDO env PALERA1N_BYPASS_PASSCODE_CHECK=1 "$PALERA1N" $PALERA1N_ARGS -k "$PONGO" 2>&1 | tee "$HOST_LOG"
echo "palera1n exited with status ${PIPESTATUS[0]}" | tee -a "$HOST_LOG"

sleep "$PONGO_SETTLE_SECS"

# --- 5. payload --------------------------------------------------------------
step "Sending $(basename "$PAYLOAD") and running bootm"
echo "Once the phone visibly leaves pongoOS, Ctrl-C is fine here as well."
printf '/send %s\nbootm\n' "$PAYLOAD" | $SUDO "$PONGOTERM" 2>&1 | tee -a "$HOST_LOG"
echo "pongoterm exited with status ${PIPESTATUS[1]}" | tee -a "$HOST_LOG"
trap - INT

# --- 6. serial: interactive shell (linux) or just follow the log (m1n1) -------
if [ "$CONSOLE" = agent ]; then
  step "Booted. The console stays with console.py:"
  echo "  python3 scripts/host/console.py wait            # until the shell answers"
  echo "  python3 scripts/host/console.py run \"gpu-probe\""
  echo "  python3 scripts/host/console.py attach          # type yourself"
elif [ "$MODE" != "m1n1" ] && [ -n "$CAT_PID" ]; then
  step "Opening the serial shell. Press Enter for a prompt; leave with Ctrl-A, K, Y."
  # Only one program can read the port, so the background capture stops here
  # and screen takes over. screen -L logs into the current directory.
  kill "$CAT_PID" 2>/dev/null; CAT_PID=""
  exec 3<&-
  ( cd "$LOG_DIR" && screen -L "$SERIAL_DEV" "$SERIAL_BAUD" )
  if [ -f "$LOG_DIR/screenlog.0" ]; then
    mv "$LOG_DIR/screenlog.0" "$LOG_DIR/shell-$STAMP-$MODE.log"
    echo "Shell log: $LOG_DIR/shell-$STAMP-$MODE.log"
  fi
else
  step "Following serial output (Ctrl-C to stop)"
  tail -f "$SERIAL_LOG"
fi
