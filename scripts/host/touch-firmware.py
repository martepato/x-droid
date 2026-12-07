#!/usr/bin/env python3
"""Builds the iPhone X touch firmware files from Apple's public IPSW.

The touch controller has no firmware of its own: the host uploads it at every
boot. The kernel driver (apple_hidspi_ts, from OrchardLinux) reads it as
/lib/firmware/apple/d221-touch-<variant>.bin, a list of upload steps that
Orchard's converter produces from Firmware/D221_Multitouch.im4p in the IPSW.

This script
  1. checks out OrchardLinux/orchard at the commit pinned in pins.env,
  2. downloads only that one member of the IPSW (HTTP range requests, a few
     hundred KB instead of 6 GB) and checks it against the recipe's hash,
  3. runs Orchard's recipe for the three touch variants and checks each
     result against the recipe's hash,
  4. writes them to firmware/apple/ in this repo (git-ignored: Apple's code,
     never committed).

Runs on macOS or Linux with python3 and git. No arguments.
"""

import hashlib
import io
import json
import os
import re
import subprocess
import sys
import urllib.request
import zipfile

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CACHE = os.path.join(REPO, '.cache', 'orchard')
OUT = os.path.join(REPO, 'firmware')
DEVICE = 'd221'
WANTED = 'd221-touch'   # outputs of the recipe whose name contains this


def pins():
    values = {}
    for line in open(os.path.join(REPO, 'pins.env')):
        match = re.match(r'^([A-Z0-9_]+)="(.*)"\s*$', line)
        if match:
            values[match.group(1)] = match.group(2)
    return values


def git(*args):
    subprocess.run(('git', '-C', CACHE) + args, check=True)


def checkout(repo, commit):
    head = subprocess.run(('git', '-C', CACHE, 'rev-parse', 'HEAD'),
                          capture_output=True, text=True).stdout.strip()
    if head == commit:
        return
    os.makedirs(CACHE, exist_ok=True)
    git('init', '-q')
    subprocess.run(('git', '-C', CACHE, 'remote', 'remove', 'origin'),
                   stderr=subprocess.DEVNULL)
    git('remote', 'add', 'origin', repo)
    git('fetch', '-q', '--depth', '1', 'origin', commit)
    git('checkout', '-q', '--detach', 'FETCH_HEAD')


class HTTPRange(io.RawIOBase):
    """A remote file that zipfile can seek in; reads become range requests."""

    def __init__(self, url):
        self.url, self.pos = url, 0
        request = urllib.request.Request(url, method='HEAD')
        with urllib.request.urlopen(request, timeout=60) as reply:
            self.size = int(reply.headers['Content-Length'])

    def seekable(self):
        return True

    def readable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=0):
        self.pos = (offset, self.pos + offset, self.size + offset)[whence]
        return self.pos

    def readinto(self, buffer):
        count = min(len(buffer), self.size - self.pos)
        if count <= 0:
            return 0
        request = urllib.request.Request(
            self.url, headers={'Range': 'bytes=%d-%d' % (self.pos, self.pos + count - 1)})
        with urllib.request.urlopen(request, timeout=120) as reply:
            data = reply.read()
        buffer[:len(data)] = data
        self.pos += len(data)
        return len(data)


def main():
    pin = pins()
    print('==> Orchard at', pin['ORCHARD_COMMIT'][:12])
    checkout(pin['ORCHARD_REPO'], pin['ORCHARD_COMMIT'])
    sys.path.insert(0, os.path.join(CACHE, 'src'))
    from orchard import recipe as orchard_recipe

    recipe = json.load(open(os.path.join(CACHE, 'devices', DEVICE, 'firmware.json')))
    outputs = [o for o in recipe['outputs'] if WANTED in o['destination']]
    if not outputs:
        sys.exit('ERROR: the recipe has no %s outputs' % WANTED)

    ipsw = recipe['ipsw']
    print('==> Reading from the iOS %s (%s) IPSW on Apple\'s CDN' % (ipsw['version'], ipsw['build']))
    archive = zipfile.ZipFile(io.BufferedReader(HTTPRange(ipsw['url']), buffer_size=1 << 20))

    def read_input(name):
        member = recipe['inputs'][name]['ipsw']['zip']
        print('    ' + member)
        return archive.read(member)

    # Checks every input and every output against the hashes in the recipe.
    results = orchard_recipe.run(recipe, read_input, outputs)

    print('==> Writing')
    for destination, data in sorted(results.items()):
        path = os.path.join(OUT, destination.replace('lib/firmware/', '', 1))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'wb') as handle:
            handle.write(data)
        print('    %s  %d bytes  sha256 %s' % (os.path.relpath(path, REPO), len(data),
                                             hashlib.sha256(data).hexdigest()[:16]))
    print()
    print('For Android, copy them onto the phone (docs/TOUCH.md):')
    print('  /private/preboot/android/firmware/apple/')


if __name__ == '__main__':
    main()
