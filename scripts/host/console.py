#!/usr/bin/env python3
"""Serial console to the phone (DCSD cable) that scripts and Claude can drive.

    console.py serve [--detach]    hold the port, log everything to logs/
    console.py run "gpu-probe"     run a shell command, print its output,
                                   exit with its exit code
    console.py wait [--timeout S]  wait until the phone's shell answers
    console.py attach              type into the console yourself (Ctrl-C quits)
    console.py log [-n LINES]      print the end of the current log
    console.py status | stop

boot.sh starts the server when CONSOLE="agent". One process holds the serial
port and logs every byte from the first boot line on (logs/console-*.log, not
in git: it contains device identifiers); any number of clients talk to it
through a Unix socket in .cache/. Pure Python, macOS and Linux.
"""

import argparse
import os
import re
import secrets
import select
import signal
import socket
import subprocess
import sys
import termios
import time

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CACHE = os.path.join(REPO, ".cache")
SOCK = os.path.join(CACHE, "console.sock")
PIDFILE = os.path.join(CACHE, "console.pid")
LOGLINK = os.path.join(CACHE, "console.log")   # points at the current log
LOGS = os.path.join(REPO, "logs")
BAUDS = {9600: termios.B9600, 19200: termios.B19200, 38400: termios.B38400,
         57600: termios.B57600, 115200: termios.B115200}


def die(msg, code=1):
    sys.stderr.write(f"console: {msg}\n")
    sys.exit(code)


def find_device():
    for d in sorted(os.listdir("/dev")):
        if d.startswith("cu.usbserial-") or d.startswith("ttyUSB"):
            return "/dev/" + d
    return None


def server_pid():
    try:
        pid = int(open(PIDFILE).read())
        os.kill(pid, 0)
        return pid
    except (OSError, ValueError):
        return None


# --- server -------------------------------------------------------------------

def open_serial(dev, baud):
    fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0                                                  # iflag
    attrs[1] = 0                                                  # oflag
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL       # cflag
    attrs[3] = 0                                                  # lflag
    attrs[4] = attrs[5] = BAUDS[baud]
    attrs[6][termios.VMIN] = 0
    attrs[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    return fd


def serve(dev, baud, tag):
    os.makedirs(CACHE, exist_ok=True)
    os.makedirs(LOGS, exist_ok=True)
    if server_pid():
        die("a console server is already running (console.py stop)")
    fd = open_serial(dev, baud)
    logpath = os.path.join(LOGS, f"console-{time.strftime('%Y%m%d-%H%M%S')}-{tag}.log")
    log = open(logpath, "ab", buffering=0)
    for p in (SOCK, LOGLINK):
        if os.path.lexists(p):
            os.unlink(p)
    os.symlink(logpath, LOGLINK)
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    listener.bind(SOCK)
    listener.listen(8)
    open(PIDFILE, "w").write(str(os.getpid()))
    clients = []

    def shutdown(*_):
        for p in (SOCK, PIDFILE):
            if os.path.exists(p):
                os.unlink(p)
        sys.exit(0)

    signal.signal(signal.SIGTERM, shutdown)
    signal.signal(signal.SIGINT, shutdown)
    print(f"console: {dev} at {baud}, log {os.path.relpath(logpath, REPO)}", flush=True)

    while True:
        ready, _, _ = select.select([fd, listener] + clients, [], [], 1.0)
        for r in ready:
            if r is fd:
                try:
                    data = os.read(fd, 4096)
                except BlockingIOError:
                    continue
                except OSError as e:
                    log.write(f"\n[console: serial read failed: {e}]\n".encode())
                    shutdown()
                if not data:
                    continue
                log.write(data)
                for c in list(clients):
                    try:
                        c.sendall(data)
                    except OSError:
                        clients.remove(c)
            elif r is listener:
                conn, _ = listener.accept()
                clients.append(conn)
            else:
                try:
                    data = r.recv(4096)
                except OSError:
                    data = b""
                if not data:
                    clients.remove(r)
                    r.close()
                    continue
                write_all(fd, data)


def write_all(fd, data):
    # The port is non-blocking: a write larger than the free output buffer
    # is partial, and a bulk push (push-file.py) would lose the rest. Block
    # until it is out; the socket then holds clients to the line rate.
    while data:
        try:
            data = data[os.write(fd, data):]
        except BlockingIOError:
            select.select([], [fd], [], 1.0)


def start_detached(dev, baud, tag):
    os.makedirs(CACHE, exist_ok=True)
    errlog = open(os.path.join(CACHE, "console-server.err"), "ab")
    subprocess.Popen([sys.executable, os.path.abspath(__file__), "serve",
                      "--device", dev, "--baud", str(baud), "--tag", tag],
                     stdin=subprocess.DEVNULL, stdout=errlog, stderr=errlog,
                     start_new_session=True)
    for _ in range(50):
        if os.path.exists(SOCK) and server_pid():
            print(f"console: server running, log {os.path.relpath(os.path.realpath(LOGLINK), REPO)}")
            return
        time.sleep(0.1)
    die(f"server did not start; see {os.path.join(CACHE, 'console-server.err')}")


# --- clients ------------------------------------------------------------------

def connect():
    if not server_pid():
        die("no console server running (boot.sh with CONSOLE=agent, or console.py serve --detach)")
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(SOCK)
    return s


def run(command, timeout, quiet=False):
    """Send one command line; return (exit code or None on timeout, output)."""
    nonce = secrets.token_hex(4)
    marker = re.compile(rb"__XD_" + nonce.encode() + rb"_(\d+)__")
    s = connect()
    # $? after the command; the echoed command line itself shows a literal
    # "$?", so only the real output matches the digits.
    s.sendall(f"{command}; echo __XD_{nonce}_$?__\n".encode())
    buf = b""
    deadline = time.time() + timeout
    code = None
    while time.time() < deadline:
        ready, _, _ = select.select([s], [], [], 0.2)
        if not ready:
            continue
        data = s.recv(65536)
        if not data:
            break
        buf += data
        m = marker.search(buf)
        if m:
            code = int(m.group(1))
            buf = buf[:m.start()]
            break
    s.close()
    text = buf.replace(b"\r\n", b"\n").replace(b"\r", b"\n").decode(errors="replace")
    # The shell echoes what we typed, possibly wrapped over several lines;
    # it ends with the literal "_$?__". Everything up to that line is echo.
    echo_end = text.find("_$?__")
    if echo_end >= 0:
        nl = text.find("\n", echo_end)
        text = text[nl + 1:] if nl >= 0 else ""
    lines = text.split("\n")
    # Drop the echo of what we typed (which may wrap) and trailing blanks.
    lines = [l for l in lines if f"__XD_{nonce}_" not in l]
    while lines and not lines[-1].strip():
        lines.pop()
    out = "\n".join(lines)
    if out and not quiet:
        print(out)
    return code, out


def attach():
    s = connect()
    print("console: attached; type commands, Ctrl-C to leave (the phone keeps running)")
    try:
        while True:
            ready, _, _ = select.select([s, sys.stdin], [], [])
            if s in ready:
                data = s.recv(65536)
                if not data:
                    break
                sys.stdout.write(data.decode(errors="replace"))
                sys.stdout.flush()
            if sys.stdin in ready:
                line = sys.stdin.readline()
                if not line:
                    break
                s.sendall(line.encode())
    except KeyboardInterrupt:
        print()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("serve")
    p.add_argument("--device")
    p.add_argument("--baud", type=int, default=115200, choices=sorted(BAUDS))
    p.add_argument("--tag", default="session")
    p.add_argument("--detach", action="store_true")
    p = sub.add_parser("run")
    p.add_argument("command")
    p.add_argument("--timeout", type=float, default=30)
    p = sub.add_parser("wait")
    p.add_argument("--timeout", type=float, default=180)
    sub.add_parser("attach")
    p = sub.add_parser("log")
    p.add_argument("-n", type=int, default=60)
    sub.add_parser("status")
    sub.add_parser("stop")
    args = ap.parse_args()

    if args.cmd == "serve":
        dev = args.device or find_device()
        if not dev:
            die("no /dev/cu.usbserial-* found; plug in the DCSD cable")
        if args.detach:
            start_detached(dev, args.baud, args.tag)
        else:
            serve(dev, args.baud, args.tag)
    elif args.cmd == "run":
        code, _ = run(args.command, args.timeout)
        if code is None:
            die(f"no answer within {args.timeout:g} s (still booting, or the phone stopped)", 124)
        sys.exit(code)
    elif args.cmd == "wait":
        deadline = time.time() + args.timeout
        while time.time() < deadline:
            code, _ = run("true", 5, quiet=True)
            if code == 0:
                print("console: the shell answers")
                return
        die(f"the shell did not answer within {args.timeout:g} s", 124)
    elif args.cmd == "attach":
        attach()
    elif args.cmd == "log":
        if not os.path.exists(LOGLINK):
            die("no console log yet")
        data = open(LOGLINK, "rb").read().replace(b"\r\n", b"\n").replace(b"\r", b"\n")
        print("\n".join(data.decode(errors="replace").split("\n")[-args.n:]))
    elif args.cmd == "status":
        pid = server_pid()
        if pid:
            print(f"server pid {pid}, log {os.path.relpath(os.path.realpath(LOGLINK), REPO)}")
        else:
            print("no server running")
    elif args.cmd == "stop":
        pid = server_pid()
        if not pid:
            print("no server running")
            return
        os.kill(pid, signal.SIGTERM)
        print("server stopped")


if __name__ == "__main__":
    main()
