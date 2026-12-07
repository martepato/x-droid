#!/bin/bash
# Run the Metal render-pass capture on the phone booted into jailbroken iOS
# (.cache/bin/palera1n -l) and copy the dumps back to .cache/ios-capture/NAME.
#
#   scripts/host/ios-capture.sh NAME [W H] [--draw]
#
# Reaches palera1n's SSH server (port 44, root) over USB through
# scripts/host/usbmux-forward.py. Password: XD_IOS_PW (default alpine).
# The dumps are process memory: they stay in .cache (git-ignored).
set -euo pipefail
cd "$(dirname "$0")/../.."
NAME=${1:?usage: ios-capture.sh NAME [W H] [--draw]}
shift
PORT=4444
OUT=.cache/ios-capture/$NAME
mkdir -p "$OUT"
[ -x tools/ios-capture/capture ] || sh tools/ios-capture/build.sh

if ! nc -z 127.0.0.1 $PORT 2>/dev/null; then
  python3 scripts/host/usbmux-forward.py $PORT 44 > .cache/ios-capture/forward.log 2>&1 &
  sleep 1
fi
ASK=$(mktemp)
printf '#!/bin/sh\necho "%s"\n' "${XD_IOS_PW:-alpine}" > "$ASK"
chmod 700 "$ASK"
trap 'rm -f "$ASK"' EXIT
SSH=(ssh -p $PORT -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null
     -o LogLevel=ERROR root@127.0.0.1)
export SSH_ASKPASS="$ASK" SSH_ASKPASS_REQUIRE=force DISPLAY=:0

"${SSH[@]}" 'cat > /var/root/xd-capture && chmod 755 /var/root/xd-capture' < tools/ios-capture/capture
"${SSH[@]}" "rm -rf /var/root/xd-cap && /var/root/xd-capture /var/root/xd-cap $* 1>&2 && cd /var/root && tar cf - xd-cap" \
  | tar xf - -C "$OUT" --strip-components 1
echo "capture in $OUT:"
ls "$OUT" | head
python3 scripts/host/ios-capture-scan.py "$OUT"
