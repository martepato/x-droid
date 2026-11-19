#!/usr/bin/env python3
"""Copy a small file to the phone over the serial console (base64 chunks).

    scripts/host/push-file.py LOCAL REMOTE [--mode 755]
"""
import argparse
import base64
import hashlib
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import console  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("local")
ap.add_argument("remote")
ap.add_argument("--mode", default="755")
a = ap.parse_args()
data = open(a.local, "rb").read()
b64 = base64.b64encode(data).decode()
tmp = a.remote + ".b64"
console.run(": > %s" % tmp, 30, quiet=True)
for i in range(0, len(b64), 512):
    code, _ = console.run("printf %%s '%s' >> %s" % (b64[i:i + 512], tmp), 30, quiet=True)
    if code:
        sys.exit("ERROR: chunk %d failed" % (i // 512))
console.run("base64 -d %s > %s && rm %s && chmod %s %s" % (tmp, a.remote, tmp, a.mode, a.remote), 30, quiet=True)
_, out = console.run("md5sum %s" % a.remote, 30, quiet=True)
ok = hashlib.md5(data).hexdigest() in out
print("%s -> %s: %d bytes, %s" % (a.local, a.remote, len(data), "md5 OK" if ok else "MD5 MISMATCH: " + out))
sys.exit(0 if ok else 1)
