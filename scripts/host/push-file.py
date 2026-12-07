#!/usr/bin/env python3
"""Copy a file to the phone over the serial console.

    scripts/host/push-file.py LOCAL REMOTE [--mode 755] [--chunks] [--block BYTES]
                              [--resume]

The file goes as base64 in 30 KB blocks, each streamed into `head -c N` on the
phone with the tty's echo off and checked by md5 (the UART drops a byte now
and then; such a block goes again): about 7 KB/s of file at 115200 baud. The
console server writes to the port at its pace. --chunks is the old way,
512 characters per shell command (about 1.3 KB/s), for a shell without
stty, head -c or base64 -d. Either way the result is checked by md5.

--block sets the file bytes per block (a multiple of 3): smaller blocks
survive a line that drops bytes in bursts (the DCSD cable's 6 s USB and
charger cycle, docs/POWER.md: 6144 got through where 30720 did not).
--resume keeps the bytes an interrupted push already wrote (REMOTE.dat).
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
        # the command line itself lost bytes: a fresh line, echo back on
        s.sendall(b"\x03\nstty echo\n")
        time.sleep(1)
        s.close()
        return False
    s.sendall(text)
    m = wait_for(s, ("([0-9a-f]{32})  %s[\\s\\S]*END_%s" % (re.escape(part), n)).encode(),
                 15 + 2 * len(text) / RATE)
    s.close()
    return bool(m) and m.group(1).decode() == hashlib.md5(text).hexdigest()


def push_stream(data, remote, block=BLOCK, resume=False):
    """Each block, once its md5 matches, decoded onto REMOTE.dat; --resume
    starts after the bytes REMOTE.dat already holds (whatever the block
    size before), the last partial block cut off."""
    dat, part = remote + ".dat", remote + ".part"
    t = time.time()
    have = 0
    if resume:
        # A garbled or missing answer must not count as 0: the cut below would
        # then throw away everything already pushed.
        code, out = console.run("wc -c < %s 2>/dev/null || echo NONE" % dat, 30, quiet=True)
        sizes = re.findall(r"^(\d+|NONE)\s*$", out, re.M)
        if code or not sizes:
            sys.exit("ERROR: no answer for the size of %s; nothing changed" % dat)
        have = 0 if sizes[-1] == "NONE" else int(sizes[-1])
        have -= have % block
        if have:
            console.run("head -c %d %s > %s.cut && mv %s.cut %s" % (have, dat, dat, dat, dat),
                        60, quiet=True)
        else:
            console.run(": > %s" % dat, 30, quiet=True)
        print("resuming at byte %d of %d" % (have, len(data)), flush=True)
    else:
        console.run(": > %s" % dat, 30, quiet=True)
    blocks = range(have, len(data), block)
    for k, i in enumerate(blocks):
        text = base64.encodebytes(data[i:i + block])    # 76-character lines
        for attempt in range(12):
            if push_block(text, part):
                break
            print("block %d/%d: bytes lost on the line, again" % (k + 1, len(blocks)), flush=True)
        else:
            sys.exit("ERROR: block %d never arrived whole (--resume goes on from it)" % (k + 1))
        code, out = console.run("base64 -d %s >> %s" % (part, dat), 30, quiet=True)
        if code:
            sys.exit("ERROR: base64 -d failed: %s" % out)
    code, out = console.run("mv %s %s && rm -f %s" % (dat, remote, part), 60, quiet=True)
    if code:
        sys.exit("ERROR: mv failed: %s" % out)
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
ap.add_argument("--block", type=int, default=BLOCK)
ap.add_argument("--resume", action="store_true")
a = ap.parse_args()
if a.block % 3:
    sys.exit("ERROR: --block must be a multiple of 3")
data = open(a.local, "rb").read()
secs = (push_chunks(data, a.remote) if a.chunks
        else push_stream(data, a.remote, a.block, a.resume))
console.run("chmod %s %s" % (a.mode, a.remote), 30, quiet=True)
_, out = console.run("md5sum %s" % a.remote, 30, quiet=True)
ok = hashlib.md5(data).hexdigest() in out
print("%s -> %s: %d bytes in %.0f s, %s" % (a.local, a.remote, len(data), secs,
                                             "md5 OK" if ok else "MD5 MISMATCH: " + out))
sys.exit(0 if ok else 1)
