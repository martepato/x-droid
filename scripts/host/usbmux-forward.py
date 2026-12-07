#!/usr/bin/env python3
"""Forward a local TCP port to a TCP port on the USB-connected iPhone
through macOS's usbmuxd (what libimobiledevice's iproxy does), so the
jailbroken iOS's SSH server (palera1n: port 44) is reachable as localhost.

    scripts/host/usbmux-forward.py [LOCAL_PORT [DEVICE_PORT]]   # default 4444 44

Runs until Ctrl-C. Uses only the standard library. The phone's usbmux
device ID is looked up again for every connection: it changes whenever the
phone reconnects (each reboot), and a forwarder holding an old ID gets every
connection refused (usbmuxd result 2, "bad device"; ssh then reports
"kex_exchange_identification: read: Connection reset by peer").
"""
import plistlib
import socket
import struct
import sys
import threading

MUXD = "/var/run/usbmuxd"


def mux_request(sock, msg, tag):
    body = plistlib.dumps(msg)
    sock.sendall(struct.pack("<IIII", 16 + len(body), 1, 8, tag) + body)
    hdr = recv_exact(sock, 16)
    length = struct.unpack("<I", hdr[:4])[0]
    return plistlib.loads(recv_exact(sock, length - 16))


def recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("usbmuxd closed the connection")
        buf += chunk
    return buf


def base_msg(kind):
    return {"MessageType": kind, "ClientVersionString": "x-droid-usbmux",
            "ProgName": "usbmux-forward", "kLibUSBMuxVersion": 3}


def device_id():
    """The first USB device usbmuxd knows, or None."""
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(MUXD)
    reply = mux_request(s, base_msg("ListDevices"), 1)
    s.close()
    devs = [d for d in reply.get("DeviceList", [])
            if d.get("Properties", {}).get("ConnectionType") == "USB"]
    return devs[0]["DeviceID"] if devs else None


def connect_device(dev, port):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(MUXD)
    msg = base_msg("Connect")
    msg.update({"DeviceID": dev, "PortNumber": socket.htons(port)})
    reply = mux_request(s, msg, 2)
    if reply.get("Number", 1) != 0:
        s.close()
        raise ConnectionError("device refused port %d (result %s)" % (port, reply.get("Number")))
    return s


def pipe(a, b):
    try:
        while True:
            data = a.recv(65536)
            if not data:
                break
            b.sendall(data)
    except OSError:
        pass
    finally:
        for s in (a, b):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


def main():
    local = int(sys.argv[1]) if len(sys.argv) > 1 else 4444
    remote = int(sys.argv[2]) if len(sys.argv) > 2 else 44
    dev = device_id()
    if dev is None:
        sys.exit("no USB iOS device seen by usbmuxd (is the phone booted into iOS and unlocked?)")
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", local))
    srv.listen(8)
    print("forwarding localhost:%d -> device %s port %d" % (local, dev, remote), flush=True)
    while True:
        c, _ = srv.accept()
        try:
            dev = device_id()
            if dev is None:
                raise ConnectionError("no USB iOS device seen by usbmuxd")
            d = connect_device(dev, remote)
        except (ConnectionError, OSError) as e:
            print("connect failed:", e, flush=True)
            c.close()
            continue
        threading.Thread(target=pipe, args=(c, d), daemon=True).start()
        threading.Thread(target=pipe, args=(d, c), daemon=True).start()


if __name__ == "__main__":
    main()
