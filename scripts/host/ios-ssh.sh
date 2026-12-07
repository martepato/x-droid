#!/bin/bash
# Run a command on the phone booted into jailbroken iOS (palera1n -l) over
# USB: palera1n's SSH server (port 44, root) through usbmux-forward.py.
#
#   scripts/host/ios-ssh.sh 'command'          (stdin/stdout pass through)
#   scripts/host/ios-ssh.sh --install-key      (once: allow the repo's key)
#
# Login: with the repo's key (.cache/ios-ssh/id_ed25519, created here, never
# committed) once --install-key has put it into root's authorized_keys on
# the phone; then key only, never the password, so a missing key fails
# instead of falling back. Without the key file, and for --install-key: the
# password XD_IOS_PW (default alpine, palera1n's).
set -euo pipefail
cd "$(dirname "$0")/../.."
PORT=4444
KEY=.cache/ios-ssh/id_ed25519
if ! nc -z 127.0.0.1 $PORT 2>/dev/null; then
  mkdir -p .cache/ios-capture
  python3 scripts/host/usbmux-forward.py $PORT 44 > .cache/ios-capture/forward.log 2>&1 &
  sleep 1
fi
SSH_OPTS=(-p $PORT -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)

ASK=""
trap '[ -z "$ASK" ] || rm -f "$ASK"' EXIT
with_password() {
  ASK=$(mktemp)
  printf '#!/bin/sh\necho "%s"\n' "${XD_IOS_PW:-alpine}" > "$ASK"
  chmod 700 "$ASK"
  SSH_ASKPASS="$ASK" SSH_ASKPASS_REQUIRE=force DISPLAY=:0 \
    ssh "${SSH_OPTS[@]}" -o PubkeyAuthentication=no root@127.0.0.1 "$@"
}

if [ "${1:-}" = "--install-key" ]; then
  if [ ! -f "$KEY" ]; then
    mkdir -p "$(dirname "$KEY")"
    ssh-keygen -q -t ed25519 -N "" -C "x-droid ios-ssh" -f "$KEY"
  fi
  # Shell built-ins plus mkdir/chmod only: palera1n's rootless shell may
  # lack touch, grep and whoami (its tools live under /var/jb).
  with_password 'PATH=/var/jb/usr/bin:/var/jb/bin:$PATH; f=$HOME/.ssh/authorized_keys;
    mkdir -p "$HOME/.ssh" && chmod 700 "$HOME/.ssh" && : >> "$f" && IFS= read -r k &&
    have=; while IFS= read -r l; do [ "$l" = "$k" ] && have=1; done < "$f";
    { [ -n "$have" ] || printf "%s\n" "$k" >> "$f"; } &&
    chmod 600 "$f" && echo "key installed in $f"' < "$KEY.pub"
  exit 0
fi

if [ -f "$KEY" ]; then
  exec ssh "${SSH_OPTS[@]}" -i "$KEY" -o IdentitiesOnly=yes -o BatchMode=yes \
    -o PreferredAuthentications=publickey root@127.0.0.1 "$@"
fi
with_password "$@"
