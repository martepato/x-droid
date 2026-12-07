#!/usr/bin/env python3
"""Builds the iPhone X Wi-Fi and Bluetooth firmware files from Apple's IPSW.

The D221's BCM4357B1 ("herculesk" module, Murata or USI) needs, from the
iOS root filesystem of the IPSW that Orchard's D221 recipe pins (iOS 16.7.16):

  Wi-Fi (brcmfmac, docs/WIFI.md), from the AppleBCMWLAN DriverKit extension's
  Firmware/C-4357__s-B1/ folder, under the names brcmfmac asks for with
  brcm,board-type = "apple,herculesk":
    brcm/brcmfmac4357-pcie.apple,herculesk.bin          herculesk.trx
    brcm/brcmfmac4357-pcie.apple,herculesk.clm_blob     herculesk.clmb
    brcm/brcmfmac4357-pcie.apple,herculesk.txcap_blob   herculesk.txcb
    brcm/brcmfmac4357-pcie.apple,herculesk-GINS-m-5.3.txt   Murata NVRAM
    brcm/brcmfmac4357-pcie.apple,herculesk-GINS-u-6.1.txt   USI NVRAM
    brcm/brcmfmac4357-pcie.apple,herculesk.txt          one of the two

  Bluetooth (hci_bcm/btbcm, docs/BLUETOOTH.md): the Patchram streams embedded
  in /usr/sbin/BlueTool, selected by their sha256:
    brcm/BCM.apple,d221-MUR.hcd     Hercules, Murata
    brcm/BCM.apple,d221-USI.hcd     Hercules, USI
    brcm/BCM.apple,d221.hcd         one of the two (the name btbcm asks for)

brcmfmac does not read the BCM4357's OTP (it resets the SoC), so nothing on
the phone says which vendor's module it has. The unsuffixed .txt and .hcd
are copies of one vendor's files: BRCM_MODULE_VENDOR=murata (the default, as
Orchard's iPhone 8 Plus) or usi. Both vendors' files are kept as well.

This script
  1. checks out OrchardLinux/orchard at ORCHARD_COMMIT (pins.env), whose
     d221 recipe pins the IPSW (URL, size, sha256) and the Wi-Fi files,
  2. reads only the needed files out of the IPSW's root filesystem image,
     with Orchard's reader (HTTP range requests through the zip, the UDIF
     image and APFS: about 15 MB of 6 GB), or with --dmg out of a local copy
     of that image (scripts/host/ios-dyld.py fetch-os writes .cache/ios/os.dmg),
  3. checks every input and output against the recipe's hashes and against
     the BRCM_* hashes in pins.env,
  4. writes them to firmware/brcm/ (git-ignored: Apple's code, never
     committed; images built with them must never be published).

Files already in firmware/brcm/ with the pinned hashes are not fetched again.
Runs on macOS or Linux with python3 and git.

    scripts/host/brcm-firmware.py [--dmg .cache/ios/os.dmg]
"""

import argparse
import hashlib
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(REPO, 'firmware', 'brcm')
DEVICE = 'd221'

# touch-firmware.py's pins.env reader and Orchard checkout (.cache/orchard)
_spec = importlib.util.spec_from_file_location('touch_firmware', os.path.join(HERE, 'touch-firmware.py'))
touch_firmware = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(touch_firmware)

WIFI = 'brcmfmac4357-pcie.apple,herculesk'
BT = 'BCM.apple,' + DEVICE

# file name in firmware/brcm/ -> pins.env variable with its sha256
PINNED = {
    WIFI + '.bin': 'BRCM_WIFI_BIN_SHA256',
    WIFI + '.clm_blob': 'BRCM_WIFI_CLM_SHA256',
    WIFI + '.txcap_blob': 'BRCM_WIFI_TXCAP_SHA256',
    WIFI + '-GINS-m-5.3.txt': 'BRCM_WIFI_NVRAM_MURATA_SHA256',
    WIFI + '-GINS-u-6.1.txt': 'BRCM_WIFI_NVRAM_USI_SHA256',
    BT + '-MUR.hcd': 'BRCM_BT_HCD_MURATA_SHA256',
    BT + '-USI.hcd': 'BRCM_BT_HCD_USI_SHA256',
}
# the unsuffixed names brcmfmac and btbcm ask for, per module vendor
VENDORS = {
    'murata': {WIFI + '.txt': WIFI + '-GINS-m-5.3.txt', BT + '.hcd': BT + '-MUR.hcd'},
    'usi': {WIFI + '.txt': WIFI + '-GINS-u-6.1.txt', BT + '.hcd': BT + '-USI.hcd'},
}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def bluetooth_recipe(pin, ipsw):
    """The Bluetooth part in Orchard's recipe form (its D221 recipe has none
    yet; its d111/j120/j172 recipes use the same input and step)."""
    return {
        'schema': 2,
        'ipsw': ipsw,
        'inputs': {'BlueTool': {'ipsw': {'rootfs': 'usr/sbin/BlueTool'},
                                'sha256': pin['BRCM_BLUETOOL_SHA256']}},
        'outputs': [
            {'destination': 'lib/firmware/brcm/' + name, 'sha256': pin[var],
             'steps': [{'step': 'bluetool-hcd@1', 'input': 'BlueTool'}]}
            for name, var in PINNED.items() if name.startswith(BT)],
    }


class LocalFile:
    """A local file with the read(offset, length)/size interface of Orchard's readers."""

    def __init__(self, path):
        self.handle = open(path, 'rb')
        self.size = os.fstat(self.handle.fileno()).st_size

    def read(self, offset, length):
        self.handle.seek(offset)
        data = self.handle.read(length)
        if len(data) != length:
            raise ValueError('short read from the local image')
        return data


def local_volume(path):
    """The APFS system volume of a local copy of the IPSW's root image."""
    from orchard.apple import apfs, udif
    image = udif.Udif(LocalFile(path))
    partitions = [p for p in image.partitions if 'APFS' in p[0]]
    if len(partitions) != 1:
        sys.exit('ERROR: expected one APFS partition in ' + path)
    return apfs.Volume(apfs.Container(image, partitions[0][1] * udif.SECTOR))


def existing(pin):
    """The pinned files firmware/brcm/ already holds with their pinned hashes."""
    found = {}
    for name, var in PINNED.items():
        try:
            with open(os.path.join(OUT, name), 'rb') as handle:
                data = handle.read()
        except OSError:
            continue
        if sha256(data) == pin[var]:
            found[name] = data
    return found


def fetch(pin, dmg):
    """The pinned files, read from the IPSW (or the local root image) and checked."""
    print('==> Orchard at', pin['ORCHARD_COMMIT'][:12])
    touch_firmware.checkout(pin['ORCHARD_REPO'], pin['ORCHARD_COMMIT'])
    sys.path.insert(0, os.path.join(touch_firmware.CACHE, 'src'))
    from orchard import recipe as orchard_recipe

    recipe = json.load(open(os.path.join(touch_firmware.CACHE, 'devices', DEVICE, 'firmware.json')))
    wifi_outputs = [o for o in recipe['outputs'] if WIFI in o['destination']
                    and os.path.basename(o['destination']) in PINNED]
    if len(wifi_outputs) != len([n for n in PINNED if n.startswith(WIFI)]):
        sys.exit('ERROR: the d221 recipe at ORCHARD_COMMIT lacks some of the Wi-Fi files')
    bluetooth = bluetooth_recipe(pin, recipe['ipsw'])
    orchard_recipe.supported(bluetooth)

    ipsw = recipe['ipsw']
    remote = None
    if dmg:
        print('==> Reading the iOS %s (%s) root filesystem from %s' % (ipsw['version'], ipsw['build'], dmg))
        volume = local_volume(dmg)

        def system_file(path):
            return volume.read(path)[0]
    else:
        from orchard.apple.remote_ipsw import Ipsw
        print('==> Reading from the iOS %s (%s) IPSW on Apple\'s CDN' % (ipsw['version'], ipsw['build']))
        remote = Ipsw(ipsw['url'], ipsw['bytes'])

        def system_file(path):
            return remote.system_file(path)

    def reader(source):
        def read(name):
            path = source['inputs'][name]['ipsw']['rootfs']
            print('    /' + path)
            return system_file(path)
        return read

    # Orchard checks every input and every output against the recipe's hashes.
    results = orchard_recipe.run(recipe, reader(recipe), wifi_outputs)
    results.update(orchard_recipe.run(bluetooth, reader(bluetooth)))
    if remote:
        print('    read %.1f MB of the IPSW' % (remote.remote.downloaded / 1e6))

    files = {}
    for destination, data in results.items():
        name = os.path.basename(destination)
        if sha256(data) != pin[PINNED[name]]:
            sys.exit('ERROR: %s differs from %s in pins.env' % (name, PINNED[name]))
        files[name] = data
    if set(files) != set(PINNED):
        sys.exit('ERROR: not every file was made')
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--dmg', help="local copy of the IPSW's root filesystem image "
                        '(.cache/ios/os.dmg from scripts/host/ios-dyld.py fetch-os)')
    args = parser.parse_args()

    pin = touch_firmware.pins()
    missing = [var for var in list(PINNED.values()) + ['BRCM_BLUETOOL_SHA256'] if var not in pin]
    if missing:
        sys.exit('ERROR: pins.env lacks ' + ', '.join(missing))
    vendor = os.environ.get('BRCM_MODULE_VENDOR', 'murata').lower()
    if vendor not in VENDORS:
        sys.exit('ERROR: BRCM_MODULE_VENDOR must be murata or usi, not ' + vendor)

    files = existing(pin)
    if set(files) == set(PINNED):
        print('==> firmware/brcm/ already has the pinned files')
    else:
        files = fetch(pin, args.dmg)
    for name, source in VENDORS[vendor].items():
        files[name] = files[source]

    print('==> firmware/brcm/ (module vendor: %s; the unsuffixed .txt and .hcd are its files)' % vendor)
    os.makedirs(OUT, exist_ok=True)
    for name, data in sorted(files.items()):
        path = os.path.join(OUT, name)
        try:
            with open(path, 'rb') as handle:
                unchanged = handle.read() == data
        except OSError:
            unchanged = False
        if not unchanged:
            with open(path + '.tmp', 'wb') as handle:
                handle.write(data)
            os.replace(path + '.tmp', path)
        print('    %s  %d bytes  sha256 %s' % (os.path.relpath(path, REPO), len(data), sha256(data)[:16]))
    print()
    print('Apple\'s files: never commit them, never publish images built with them.')


if __name__ == '__main__':
    main()
