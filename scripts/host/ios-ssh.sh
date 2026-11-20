#!/bin/bash
# Run a command on the phone booted into jailbroken iOS (palera1n -l) over
# USB: palera1n's SSH server (port 44, root) through usbmux-forward.py.
#
#   scripts/host/ios-ssh.sh 'command'          (stdin/stdout pass through)
#
# Password: XD_IOS_PW (default alpine).
set -euo pipefail
cd "$(dirname "$0")/../.."
PORT=4444
if ! nc -z 127.0.0.1 $PORT 2>/dev/null; then
  mkdir -p .cache/ios-capture
  python3 scripts/host/usbmux-forward.py $PORT 44 > .cache/ios-capture/forward.log 2>&1 &
  sleep 1
fi
ASK=$(mktemp)
printf '#!/bin/sh\necho "%s"\n' "${XD_IOS_PW:-alpine}" > "$ASK"
chmod 700 "$ASK"
trap 'rm -f "$ASK"' EXIT
export SSH_ASKPASS="$ASK" SSH_ASKPASS_REQUIRE=force DISPLAY=:0
ssh -p $PORT -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR \
    root@127.0.0.1 "$@"
