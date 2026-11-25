#!/usr/bin/env python3
"""Copy a file to the phone over the serial console.

    scripts/host/push-file.py LOCAL REMOTE [--mode 755] [--chunks]

The file goes as base64 in 30 KB blocks, each streamed into `head -c N` on the
phone with the tty's echo off and checked by md5 (the UART drops a byte now
and then; such a block goes again): about 7 KB/s of file at 115200 baud. The
console server writes to the port at its pace. --chunks is the old way,
512 characters per shell command (about 1.3 KB/s), for a shell without
stty, head -c or base64 -d. Either way the result is checked by md5.
"""
import argparse
import base64
import hashlib
import os
import re
import secrets
import select
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import console  # noqa: E402


def wait_for(s, pattern, timeout):
    buf, deadline = b"", time.time() + timeout
    while time.time() < deadline:
        if select.select([s], [], [], 0.5)[0]:
            data = s.recv(65536)
            if not data:
                break
            buf += data
            m = re.search(pattern, buf)
            if m:
                return m
    return None


BLOCK = 30720        # bytes of file per block: a multiple of 3, so no block but the
                     # last ends in base64 padding (base64 -d stops at the first "=")
RATE = 8000          # base64 bytes per second the line carries, roughly


def push_block(text, part):
    """Stream one block of base64 text into PART; True if it arrived whole.
    The phone's UART drops a byte now and then (input overruns: the DCSD
    cable has no flow control), so head -c may never get its count: timeout
    ends it, and the md5 tells."""
    n = secrets.token_hex(4)
    s = console.connect()
    # The typed line echoes RDY_""n and END_""n literally; only the commands'
    # own output joins them, so the markers match nothing but that output.
    s.sendall(('stty -echo; echo RDY_""%s; timeout %d head -c %d > %s; '
               'stty echo; md5sum %s; echo END_""%s\n'
               % (n, 5 + 2 * len(text) // RATE, len(text), part, part, n)).encode())
    if not wait_for(s, ("RDY_" + n).encode(), 30):
        sys.exit("ERROR: the phone did not get ready for the stream")
    s.sendall(text)
    m = wait_for(s, ("([0-9a-f]{32})  %s[\\s\\S]*END_%s" % (re.escape(part), n)).encode(),
                 15 + 2 * len(text) / RATE)
    s.close()
    return bool(m) and m.group(1).decode() == hashlib.md5(text).hexdigest()


def push_stream(data, remote):
    tmp, part = remote + ".b64", remote + ".part"
    t = time.time()
    console.run(": > %s" % tmp, 30, quiet=True)
    blocks = range(0, len(data), BLOCK)
    for k, i in enumerate(blocks):
        text = base64.encodebytes(data[i:i + BLOCK])    # 76-character lines
        for attempt in range(6):
            if push_block(text, part):
                break
            print("block %d/%d: bytes lost on the line, again" % (k + 1, len(blocks)), flush=True)
        else:
            sys.exit("ERROR: block %d never arrived whole" % (k + 1))
        console.run("cat %s >> %s" % (part, tmp), 30, quiet=True)
    code, out = console.run("base64 -d %s > %s && rm %s %s" % (tmp, remote, tmp, part), 60, quiet=True)
    if code:
        sys.exit("ERROR: base64 -d failed: %s" % out)
    return time.time() - t


def push_chunks(data, remote):
    b64 = base64.b64encode(data).decode()
    tmp = remote + ".b64"
    t = time.time()
    console.run(": > %s" % tmp, 30, quiet=True)
    for i in range(0, len(b64), 512):
        code, _ = console.run("printf %%s '%s' >> %s" % (b64[i:i + 512], tmp), 30, quiet=True)
        if code:
            sys.exit("ERROR: chunk %d failed" % (i // 512))
    console.run("base64 -d %s > %s && rm %s" % (tmp, remote, tmp), 30, quiet=True)
    return time.time() - t


ap = argparse.ArgumentParser()
ap.add_argument("local")
ap.add_argument("remote")
ap.add_argument("--mode", default="755")
ap.add_argument("--chunks", action="store_true")
a = ap.parse_args()
data = open(a.local, "rb").read()
secs = (push_chunks if a.chunks else push_stream)(data, a.remote)
console.run("chmod %s %s" % (a.mode, a.remote), 30, quiet=True)
_, out = console.run("md5sum %s" % a.remote, 30, quiet=True)
ok = hashlib.md5(data).hexdigest() in out
print("%s -> %s: %d bytes in %.0f s, %s" % (a.local, a.remote, len(data), secs,
                                             "md5 OK" if ok else "MD5 MISMATCH: " + out))
sys.exit(0 if ok else 1)
