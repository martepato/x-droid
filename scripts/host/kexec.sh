#!/bin/bash
# Boot the freshly built kernel on the phone without DFU: the running Linux
# loads it with kexec and jumps into it (no iBoot, pongoOS or m1n1). The
# kernel comes from out/Image.gz: scripts/host/build-kernel-mac.sh builds it
# on the Mac (or the Linux build machine does).
#
#   scripts/host/kexec.sh [--bootargs "COMMAND LINE"]
#
# Default command line: out/bootargs.txt (what the last build-payload.py run
# wrote); nr_cpus=1 is always added. The A11's secondary CPUs start through
# spin tables and can never be stopped again, so arm64 kexec needs a kernel
# that knows only one CPU, the running one as well as the next.
#
# Needs: the phone in Linux with the console server running (boot.sh with
# CONSOLE=agent, or console.py serve --detach), a running kernel with
# CONFIG_KEXEC_FILE booted with nr_cpus=1, and the USB network up (the Mac is
# 172.16.42.2). The device tree stays the running kernel's (m1n1's): a change
# to the device tree or to m1n1 still needs a full boot (boot.sh).
#
# What it does: rebuilds the ramdisk with the current tools and firmware
# (build-payload.py, which also refreshes the m1n1 payload for boot.sh),
# serves out/Image.gz, out/initramfs-fw.gz and the kexec-load tool over HTTP
# on 172.16.42.2, has the phone fetch, check and start them, and waits for
# the new kernel's shell.
set -euo pipefail
cd "$(dirname "$0")/../.."

BOOTARGS=""
if [ "${1:-}" = "--bootargs" ]; then BOOTARGS="$2"; shift 2; fi
[ -z "$BOOTARGS" ] && BOOTARGS="$(cat out/bootargs.txt)"
case " $BOOTARGS " in *" nr_cpus=1 "*) ;; *) BOOTARGS="$BOOTARGS nr_cpus=1" ;; esac
case "$BOOTARGS" in *"'"*) echo "ERROR: no single quotes in the command line" >&2; exit 1 ;; esac

HOST=172.16.42.2
PORT=8642
STAGE=.cache/kexec
CON="python3 scripts/host/console.py"

if ! ifconfig 2>/dev/null | grep -q "inet $HOST "; then
  echo "ERROR: no USB network ($HOST not on any interface): is the phone in Linux?" >&2
  exit 1
fi
$CON run "true" >/dev/null || { echo "ERROR: the phone's shell does not answer" >&2; exit 1; }

echo "==> Ramdisk with the current tools and firmware"
python3 scripts/host/build-payload.py --bootargs "$BOOTARGS" | grep -E "payload|bootargs"

echo "==> Staging"
rm -rf "$STAGE" && mkdir -p "$STAGE"
cp out/Image.gz out/initramfs-fw.gz "$STAGE/"
CLANG="${CLANG:-$(command -v clang)}"
LD_LLD="${LD_LLD:-$(command -v ld.lld || echo /opt/homebrew/bin/ld.lld)}"
"$CLANG" --target=aarch64-linux-gnu -ffreestanding -nostdlib -static -fno-stack-protector \
  -fno-pie -O2 -Wall -Werror -Wno-unused-command-line-argument --ld-path="$LD_LLD" \
  -I tools/regread/include -o "$STAGE/kexec-load" tools/regread/kexec-load.c
IMAGE_MD5=$(gunzip -c "$STAGE/Image.gz" | md5 -q)
INITRD_MD5=$(md5 -q "$STAGE/initramfs-fw.gz")

python3 -m http.server "$PORT" --bind "$HOST" --directory "$STAGE" >/dev/null 2>&1 &
HTTP=$!
trap 'kill $HTTP 2>/dev/null || true; wait $HTTP 2>/dev/null || true' EXIT
sleep 1

echo "==> Phone: fetch and check"
URL="http://$HOST:$PORT"
OUT=$($CON run --timeout 60 "cd /tmp && rm -f Image Image.gz initrd kexec-load && wget -q -O Image.gz $URL/Image.gz && wget -q -O initrd $URL/initramfs-fw.gz && wget -q -O kexec-load $URL/kexec-load && chmod 755 kexec-load && gunzip -f Image.gz && md5sum Image initrd")
echo "$OUT" | grep -q "$IMAGE_MD5  Image" || { echo "ERROR: the image arrived damaged" >&2; echo "$OUT" >&2; exit 1; }
echo "$OUT" | grep -q "$INITRD_MD5  initrd" || { echo "ERROR: the ramdisk arrived damaged" >&2; echo "$OUT" >&2; exit 1; }
echo "image and ramdisk on the phone, checksums OK"

echo "==> kexec (command line: $BOOTARGS)"
# Does not return when it works: the console only sees the new kernel boot.
KOUT=$($CON run --timeout 20 "/tmp/kexec-load /tmp/Image /tmp/initrd '$BOOTARGS'" 2>&1 || true)
kill $HTTP 2>/dev/null || true
wait $HTTP 2>/dev/null || true
if echo "$KOUT" | grep -q "kexec-load: .*failed"; then
  echo "$KOUT" | grep "kexec-load" >&2
  exit 1
fi

echo "==> Waiting for the new kernel's shell"
$CON wait --timeout 180
$CON run "uname -v; cat /proc/uptime; cat /proc/cmdline"
