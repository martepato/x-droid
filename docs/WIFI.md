# Wi-Fi

**Status (2026-12-07):** Wi-Fi works on the phone. Since the first boot
with kernel patches 0011-0013 and the firmware step (2026-11-28) the DART
no longer blocks the chip's DMA and brcmfmac loads Apple's firmware
([First boot](#first-boot-2026-11-28)); Android scans, connects on 5 GHz
and passes traffic, and a saved network is joined again after a reboot
(`docs/STORAGE.md`, session 5). Suspend works with Wi-Fi loaded: the
BCM4357 acknowledges D3 and resumes hot (kernel patch 0021), deep-sleeps
while idle (0022, about 16 mA less while connected), and with 0023/0024
stays associated over s2idle and wakes the phone for packets addressed to
it (wake on WLAN). See
[Suspend: the D3 handshake](#suspend-the-d3-handshake-2026-11-28),
[Runtime deep sleep](#runtime-deep-sleep-2026-11-28-kernel-patch-0022) and
[Wake on WLAN](#wake-on-wlan-2026-11-29-kernel-patches-0023-0024). All of
0011-0013 and 0021-0024 are in the build (`docs/POWER.md`, "Standby", has
the build of 2026-11-29 with them). Open: which module vendor this unit
has (the build takes Murata's NVRAM), the unit's calibration does not
reach the driver, hotspot mode has no recorded test, and iOS's finer wake
filters are not done ([Open questions](#open-questions),
[Main risks](#main-risks)).

The chip driver is not ours: the T8015 DART and the BCM4357 support in
brcmfmac are Orchard patches for the iPhone 8 Plus, which has the same chip
and the same SoC (2026-11-26). Ours are the device-tree change, the
firmware step and the power management (0021-0024). The rest of this note
says what the hardware is, what was missing before the patches, the plan
the implementation followed, and what was measured on the phone.

PLAN.md guessed "BCM4357 over PCIe, brcmfmac". That is correct.

## Implemented (2026-11-26)

Done on 2026-11-26; compiled on the Mac, never booted that day. (Booted
since: first on 2026-11-28, see [First boot](#first-boot-2026-11-28).)

- **Kernel** (`kernel/android-patches/`, README there):
  - 0011 T8015 DART: Orchard's `drivers/iommu/0016` (PR #251), unchanged.
    Its register offsets were not re-derived from iOS's `AppleT8015DART`
    here; they are the D21-tested ones.
  - 0012 brcmfmac BCM4357: Orchard's `drivers/wifi/0019` (PR #252),
    unchanged (chip 0x4357, PCI ID 0x440a, RAM base 0x170000, `WCC_SEED`,
    no OTP read).
  - 0013 D221 device tree: `brcm,board-type = "apple,herculesk"` on
    `wifi0` and a `wifi0` alias (in `t8015-d221.dts`), so m1n1 passes the
    MAC address, `brcm,cal-blob` and the antenna SKU.
  - Compile check (Mac, LLVM, the Android build's `.config`, also `W=1`):
    `apple-dart.o`, all of `brcmfmac/` and `t8015-d221.dtb` build without
    errors or new warnings; the dtb has the alias and the board type.
- **Firmware:** `scripts/host/brcm-firmware.py` reads `herculesk.trx`,
  `.clmb`, `.txcb` and the Murata (`m-5.3`) and USI (`u-6.1`) NVRAMs out of
  the pinned IPSW's root filesystem with Orchard's range reader (about
  22 MB of the 6 GB; `--dmg .cache/ios/os.dmg` reads a local copy
  instead), checks them against Orchard's d221 recipe and the
  `BRCM_WIFI_*` hashes in `pins.env`, and writes `firmware/brcm/`
  (git-ignored): `brcmfmac4357-pcie.apple,herculesk.{bin,clm_blob,txcap_blob}`,
  `...-GINS-m-5.3.txt`, `...-GINS-u-6.1.txt`, and
  `brcmfmac4357-pcie.apple,herculesk.txt`, a copy of the NVRAM of
  `BRCM_MODULE_VENDOR` (`murata` by default, as on the D21; `usi` for the
  other module; open question 1). Tested on the Mac both ways (remote and
  local image): all hashes match.
- **Build:** `build-lineage.sh`'s TOOLS step runs it and copies the files
  into snowcastle's `prebuilts/firmware/brcm/`, which ends up in
  `vendor.img` as `/vendor/firmware/brcm/`. snowcastle patch 0015 keeps
  them out of the boot and recovery ramdisks (brcmfmac loads from
  `vendor_dlkm`). These are Apple's files: images built with them must
  never be published.
- Nothing else on the Android side (no HAL, no rc change).

### First test

On the build machine (for a USI module: `BRCM_MODULE_VENDOR=usi` in front):

```
STEP_SYNC=0 scripts/build/build-lineage.sh
```

Copy `out/android/` to the Mac. The kernel modules and the firmware are in
`vendor_dlkm.img` and `vendor.img`, which `android-update.sh` cannot
replace, so they go through iOS (`docs/ANDROID-BUILD.md`). With Android
running, `adb reboot` first, then from the repo on the Mac:

```
.cache/bin/palera1n -l
scripts/host/ios-ssh.sh 'cat > /private/preboot/android/vendor.img' < out/android/vendor.img
scripts/host/ios-ssh.sh 'cat > /private/preboot/android/vendor_dlkm.img' < out/android/vendor_dlkm.img
scripts/host/ios-ssh.sh 'ls -l /private/preboot/android/'
ls -l out/android/vendor.img out/android/vendor_dlkm.img
MODE=android scripts/host/boot.sh
```

Then on the serial console:

```
dmesg | grep -i -E 'dart|h9p|0000:01:00|brcmf|ieee80211'
lsmod | grep -E 'brcmfmac|cfg80211'
ls /sys/class/net
cat /sys/firmware/devicetree/base/soc/pcie@610000000/pci@3,0/wifi@0,0/brcm,board-type
ls -l /sys/firmware/devicetree/base/soc/pcie@610000000/pci@3,0/wifi@0,0/brcm,cal-blob
ls -l /sys/firmware/devicetree/base/soc/pcie@610000000/pci@3,0/wifi@0,0/local-mac-address
cmd wifi set-wifi-enabled enabled
cmd wifi start-scan; sleep 5; cmd wifi list-scan-results
cmd wifi connect-network <ssid> wpa2 <passphrase>
cmd wifi status
ping -c 3 8.8.8.8
dmesg | grep -i -E 'brcmf.*(trap|halted|fail)'
```

Success and failure signs are listed under "First test" in the plan below.
Never copy `brcm,cal-blob`'s bytes or the MAC address into notes or logs
that go into git.

### First boot (2026-11-28)

No session note was written for the first test itself. What the serial
logs show (`logs/`, not in git), set against the success list in the plan:

- The first boot with the patches is `logs/console-20261128-000752-android.log`
  (2026-11-28, 00:07). The boot before it (2026-11-27) still has
  `translation setup for streams 1 failed: -5` and `blocking DMA`; from
  this boot on, no log of 2026-11-28 or 2026-11-29 has either line.
- brcmfmac binds: `using brcm/brcmfmac4357-pcie for chip BCM4357/4`,
  `TxCap blob found, loading`, then `Firmware: BCM4357/4 wl0: Jan 14 2023
  ... version 13.10.688.4.0.0.79`. Chip revision 4 answers open question 3.
- m1n1 prints `ADT: Failed to get wifi-calibration-msf. Replaced module?`
  in this and every later boot: the unit's calibration is not in the
  Apple device tree m1n1 gets, so no `brcm,cal-blob` reaches brcmfmac
  (open question 2).
- Firmware traps (`TRAP 4`, `Firmware has halted or crashed`) are in one
  log only, the session of the evening of 2026-11-28 in which test modules
  for the D3, deep sleep and wake work were tried (see "Suspend: the D3
  handshake"). The other boots of both days have none.

Scans, a connection, ping and a download are recorded in the dated sections
below: scans after each resume ("Suspend: the D3 handshake"), a 5 GHz
connection with ping and a 50 MB download ("Runtime deep sleep"), and the
saved network joined again after a reboot (`docs/STORAGE.md`, sessions 4
and 5).

## What the hardware is

### Chip, bus, module

| Fact | Value | Source | Certain? |
| --- | --- | --- | --- |
| Chip | Broadcom BCM4357, stepping B1 | ADT `/arm-io/apcie/pci-bridge3/wlan` `compatible = "wlan-pcie,bcm4357"`; the iOS firmware folder is named `C-4357__s-B1` | certain |
| Bus | PCIe, root complex `apcie` (`apcie,t8015`), **port 3**, Gen 2 (`maximum-link-speed = 2`), one lane | ADT `pci-bridge3` (`apcie-port = 3`) | certain |
| PCI IDs | `14e4:440a`, subsystem `106b:4357`, class `0x028000` | our boot logs, e.g. `logs/console-20261126-200555-android.log` (`pci 0000:01:00.0: [14e4:440a]`); the iOS NVRAM files say `devid=0x440a` too | certain |
| What `440a` is | Broadcom's ID for the BCM4347 family dual-band device; bcmdhd counts the 4357 as a member of the 4347 family (`BCM4347_CHIP_GRPID` = 4347, 4357, 4361) | bcmdhd `include/bcmdevs.h` (`BCM4347_D11AC_ID 0x440a`), e.g. [Android's amlogic dhd-driver copy](https://android.googlesource.com/kernel/amlogic-tv-modules/dhd-driver/+/713e193fb5ab65e83851c87cb68d2f91d49a3492/bcmdhd.100.10.315.x/include/bcmdevs.h) | certain |
| Dual MAC (RSDB) | yes, two "slices" | the NVRAM has `slice/1/...` keys | certain |
| Module | Apple board name `herculesk`; module `GINS` from two vendors, `m` (Murata) and `u` (USI), several revisions | ADT `/arm-io/uart4/wlan` `module-instance = "herculesk"`; NVRAM names `P-herculesk_M-GINS_V-{m,u}__m-<rev>.txt` | certain (that `m`/`u` mean Murata/USI is the usual Apple convention, used by Asahi and Orchard) |
| Crystal | 37.4 MHz on the module | NVRAM `xtalfreq=37400` | certain |
| Firmware | ROM-based, `4357b1-roml/config_pcie_olympic_perf`, version 13.10.688.4.0.0.79 (2023-01-14) in iOS 16.7.16 | strings in `herculesk.trx` | certain |
| TCM RAM base | 0x170000 | bcmdhd `CR4_4347_RAM_BASE (0x170000)` for 4347/4357/4361; our own check: with base 0x170000, 706 of the firmware's Thumb function pointers land on a `push`, with 0x160000 or 0x180000 about 20 | certain |

Apple's device tree for D221 is the IPSW's `DeviceTree.d221ap.im4p`, which
`scripts/host/ios-files.py` puts into `.cache/ios/adt.bin`. It is the
template iBoot fills in, so it holds no per-unit values (MAC address,
calibration): those properties are strings such as `syscfg/WCAL` in it.

### Power, reset, clocks (ADT)

All in `.cache/ios/adt.bin`; the device tree we build already uses most of it.

| Signal | ADT | Our DT (`t8015-x.dtsi`, `t8015-d221.dts`) |
| --- | --- | --- |
| REG_ON (module power) | `uart4/wlan` `function-reg_on` -> `smc-pmu`, key `gP0e` = SMC PMU GPIO 14 | `wlan_vdd` fixed regulator on `smc_gpio 14`, active-high |
| PERST# | `pci-bridge3` `function-perst`: AP GPIO 0xa7 (167) | `port03` `reset-gpios = <&pinctrl_ap 167 GPIO_ACTIVE_LOW>` |
| CLKREQ# | `pci-bridge3` `function-clkreq`: AP GPIO 0xa3 (163) | `wifi_clkreq` pinmux 163 |
| DEVICE_WAKE | `pci-bridge3` `function-device_wake`: AP GPIO 0x28 (40), flags 0x101 | `device-wake-gpios = <&pinctrl_ap 40 GPIO_ACTIVE_HIGH>` |
| HOST_WAKE? | `uart4/wlan` `interrupts` on the AP GPIO controller, pin 0x10 (16), flags 0x03000002 | not described. Not a host wake: iOS uses it for time sync (see "Wake on WLAN") |
| Reference clock | from the SoC: `apcie` clock gates, `perst-to-refclk-delay-us = 60`, `t-refclk-to-perst = 100` | `clocks = <&ps_pcie_aux>, <&ps_pcie_ref>` |
| IOMMU | `dart-apcie3`, `compatible = "dart,t8015"`, instance `TRADDART`, 1 stream, `vm-size 0x3ffff000`; `pci-bridge3` has `function-dart_force_active` on it | `dart_apcie3`, `compatible = "apple,t8015-dart", "apple,s5l8960x-dart"` |
| MAC address | `/chosen` `mac-address-wifi0` and `uart4/wlan` `local-mac-address`, both from SysCfg `WMac` | nothing on 2026-11-26; since kernel patch 0013 the `wifi0` alias, which m1n1 needs to fill in `local-mac-address` |
| Calibration | `uart4/wlan` `wifi-calibration-msf` = SysCfg `WCAL` | nothing on 2026-11-26; with the alias m1n1 looks for it and does not find it on this phone (open question 2) |
| Antenna SKU | `uart4/wlan` `wifi-antenna-sku-info` = SysCfg `WSKU` | nothing |

Firmware also expects DEVICE_WAKE: all six D221 NVRAM files set
`device_wake_opt=1` and `host_wake_opt=0`.

The `wlan` node with Apple's tuning properties (`bcom.*`, `wlan.*`) hangs
below `uart4`, whose `compatible` is `wlan-pcie-uart,bcm4357`. The A10 port
has a small driver for that UART on T8010 (`apple,t8010-wlan-uart-provider`,
`drivers/soc/apple/apple-t8010-wlan.c`), but only its iPad device trees use
it; the iPhone 7 Plus and the iPhone 8 Plus get Wi-Fi without it.
Inferred: not needed for us either.

Bluetooth is a separate path (`/arm-io/uart1/bluetooth`, power on SMC PMU
GPIO 9) and is not part of this note.

### What already works on our phone

(Written on 2026-11-26, before kernel patches 0011-0013. Both problems
below are gone since the boot of 2026-11-28: see "First boot".)

Every Android boot since 2026-11-22 (kernel 7.3.0-rc1, Orchard's tree)
brings the link up and enumerates the chip:

```
pci 0000:00:03.0: [106b:100a] type 01 class 0x060400 PCIe Root Port
pci 0000:01:00.0: [14e4:440a] type 00 class 0x028000 PCIe Endpoint
pci 0000:01:00.0: BAR 0 [mem 0x00000000-0x00007fff 64bit]
pci 0000:01:00.0: BAR 2 [mem 0x00000000-0x003fffff 64bit]
```

So REG_ON, PERST#, the reference clock and the A11 PCIe host driver
(`drivers/pci/controller/pcie-apple-h9p.c`, `apple,t8015-pcie`, by Paul
Praschl, from the A10 port) work. Two things go wrong in the same log:

1. **The DART blocks DMA.**
   `apple-dart 604008000.iommu: translation setup for streams 1 failed: -5`,
   then `blocking DMA for streams 1: -5` and a warning from
   `iommu_setup_default_domain`. It happens in every boot. Our
   `drivers/iommu/apple-dart.c` has no entry for `apple,t8015-dart`, so the
   DART is driven with the S5L8960X register layout, and its read-back check
   fails. iOS drives this DART with its own `AppleT8015DART` kext (present in
   the 16.7.16 kernelcache), not the S5L8960X one.
2. **No driver for `14e4:440a`.** ueventd tries
   `pci:v000014E4d0000440Asv0000106Bsd00004357bc02sc80i00` and finds no
   module: our brcmfmac has no BCM4357.

## Driver status

### Linux (our Android kernel tree, OrchardLinux/linux at `ef92d0d3`)

The table is the survey of 2026-11-26, the tree without our patches. The
rows marked missing were filled the same day: see "Implemented".

| Piece | State |
| --- | --- |
| PCIe host `apple,t8015-pcie` (`pcie-apple-h9p.c`) | there, works (link up, enumeration) |
| PCI power control `pci-pwrctrl-apple-wifi.c` | there; matches our node by its second compatible `pci14e4,440a` and uses the "J172" sequence: REG_ON, wait 100 ms, DEVICE_WAKE left low. A "BCM4350" sequence that holds DEVICE_WAKE high afterwards also exists (its comment: Apple's `device_wake_opt=1` NVRAM makes the firmware depend on it) |
| T8015 DART | **missing** (see above). Since: kernel patch 0011 |
| brcmfmac BCM4357 | **missing**: no chip ID 0x4357, no PCI ID 0x440a, no firmware name, no RAM base. Mainline Linux has none either. Since: kernel patch 0012 |
| brcmfmac Apple support | there: board-type firmware names (`brcm,board-type`), Apple OTP parsing, antenna SKU, `brcm,cal-blob` (and an NVMEM `calibration` cell) uploaded with the `calload` iovar, random seed (`WCC_SEED`), `local-mac-address` from the DT. This came from Asahi Linux for the M1 Macs (BCM4377/4378/4387, see below) plus the A10 port's additions (BCM4350 OTP, "mobile devices have no SKU") |
| Kernel config | already on in the snowcastle fragments (`Pauli1Go-additions.config`): `CONFIG_PCIE_APPLE_H9P=y`, `CONFIG_PCI_PWRCTRL_APPLE_WIFI=y`, `CONFIG_APPLE_T8010_WLAN=y`, `CONFIG_CFG80211=m`, `CONFIG_BRCMFMAC=m`, `CONFIG_BRCMFMAC_PCIE=y`; the last build has `brcmfmac.ko`, `brcmfmac-wcc.ko`, `cfg80211.ko` (`/Volumes/xdroid-kbuild/android-out/.config`) |
| D221 device tree | `wifi0: wifi@0,0` below `port03`, `compatible = "apple,d221-bcm4357-wifi", "pci14e4,440a"`, REG_ON regulator, DEVICE_WAKE, `brcm,ccode-map-trivial`. **No `brcm,board-type`**, and no `wifi0` alias. Since: kernel patch 0013 adds both |
| m1n1 (`OrchardLinux/m1n1`, our pin) | `dt_set_wifi()` finds the ADT `wlan` node also below a UART (A9-A11 layout) and copies `wifi-calibration-msf` to `brcm,cal-blob` and the antenna SKU to `apple,antenna-sku`; `dt_set_mac_addresses()` copies `/chosen/mac-address-wifi0` to `local-mac-address`. Both only act on the node the **`wifi0` alias** points at, which our D221 DT lacked until kernel patch 0013 |

### What Asahi Linux added, and what applies here

Asahi's brcmfmac series for Apple's PCIe Broadcom chips
([RFC, 34 patches](https://lore.kernel.org/all/87y23nvrlo.fsf@kernel.org/T/);
[BCM4355/4364/4377 v2](https://lore.kernel.org/linux-wireless/20230131112840.14017-3-marcan@marcan.st/T/))
is in mainline. It reads the module, vendor and version from an Apple record
in the chip's OTP, and builds firmware names
`brcmfmac<chip>-pcie.<board-type>-<module>-<vendor>-<version>[-<sku>].<ext>`
with fallbacks down to `brcmfmac<chip>-pcie.<board-type>.<ext>`, where the
board type is `apple,<module-instance>` from the DT. asahi-installer's
[`asahi_firmware/wifi.py`](https://github.com/AsahiLinux/asahi-installer/blob/main/asahi_firmware/wifi.py)
renames Apple's files the same way (`.trx` -> `.bin`, `.clmb` -> `.clm_blob`,
`.txcb` -> `.txcap_blob`, `P-<board>_M-<module>_V-<vendor>__m-<version>.txt`
-> `...<board>-<module>-<vendor>-<version>.txt`). It also added the random
seed Apple firmware wants before it boots, the calibration-blob upload and
the antenna SKU.

For the BCM4357 all of that applies except the OTP read: its OTP is not where
brcmfmac reads it on the older chips (next section).

### Other A9-A11 work

- **A10, [Pauli1Go/HoolockLinux](https://github.com/Pauli1Go/HoolockLinux):**
  Wi-Fi works on the iPhone 7 Plus (station mode; AP mode does not) and the
  iPad 7, with brcmfmac, the H9P PCIe driver, PCI power control and a
  board-specific power sequence. The chip there is a BCM4355, which brcmfmac
  already knew. Its firmware notes
  ([iphone7.md](https://github.com/Pauli1Go/HoolockLinux-linux-firmware/blob/main/iphone7.md))
  name the files from the iOS 15 IPSW (`usr/share/firmware/wifi/C-4355__s-C0/`),
  and say that **without the unit's `WCAL` the firmware starts but traps
  again and again**, so an interface alone is not success. They feed
  `WMac`/`WCAL` from a SysCfg dump through m1n1 and NVMEM. snowcastle's
  `generate_firmware` copies the D11/D111 files from the iOS root at boot
  (`copy_wifi_firmwares_d11`), and the D11 DT names `brcm,board-type =
  "apple,sven"`.
- **A11, iPhone 8 Plus (D21), [iPhOmarchy](https://github.com/ryzensnyper/iPhOmarchy)
  and [OrchardLinux](https://github.com/OrchardLinux/orchard):** Wi-Fi works
  since 2026-11-26 on the same BCM4357: brcmfmac loads firmware 13.10.688.4
  with the CLM, TxCap and calibration blobs, NetworkManager connects, ping
  works, and it reconnects after suspend. Three patches did it
  ([iPhOmarchy `patches/d21-wifi-suspend-aop`](https://github.com/ryzensnyper/iPhOmarchy/tree/main/patches/d21-wifi-suspend-aop),
  merged into Orchard as [PR #251](https://github.com/OrchardLinux/orchard/pull/251)
  and [PR #252](https://github.com/OrchardLinux/orchard/pull/252)):
  1. **T8015 DART** (Orchard `kernel/patches/drivers/iommu/0016`): gives
     `apple,t8015-dart` its own hardware data, a T8020-like layout taken from
     iOS's `AppleT8015DART`: TCR at 0x100, TTBRs at 0x200, stream select
     0x34, stream command 0x20 (invalidate 0x1002, pending bits 31:12, busy
     bit 3), diag/error reflector/fetch config at 0x60/0x64/0x68. Before it,
     translation setup failed with -5, exactly our error. It also adds the
     reload path the H9P driver calls for `apple,manual-availability-iommu`.
  2. **brcmfmac BCM4357** (Orchard `kernel/patches/drivers/wifi/0019`,
     OrchardLinux/linux `837d69f`): chip ID 0x4357, PCI ID 0x440a, RAM base
     0x170000, `WCC_SEED`, firmware `brcmfmac4357-pcie`. **Reading the OTP
     shadow at ChipCommon 0x8c0 resets the whole SoC**, so it skips the OTP
     and firmware is chosen by board type alone.
  3. **D21 DT:** `brcm,board-type = "apple,pegasuse"`.

  Their notes: with the OTP skipped, the NVRAM is assumed to be Murata's (they
  install `m-5.3` as `brcmfmac4357-pcie.apple,pegasuse.txt`); suspend needs
  brcmfmac unloaded first because the BCM4357 never answers the D3 request;
  Wi-Fi does not change power draw (2.56 W vs 2.57 W). Orchard's D221 row in
  `docs/compatibility.md` says Wi-Fi "untested"; PR #251 asks for a D221
  retest. (All as read on 2026-11-26. Since then: the D3 request is
  answered here with kernel patch 0021, so nothing is unloaded for
  suspend, and Wi-Fi works on our D221.)
- **[Hoolock](https://github.com/HoolockLinux):** no Wi-Fi on A11.

## Suspend: the D3 handshake (2026-11-28)

**Problem.** brcmfmac's PCIe suspend (`brcmf_pcie_pm_enter_D3`) writes
`H2D_HOST_D3_INFORM` (0x1) to the mailbox word in shared memory, rings the
config-space mailbox (`SBMBX`, 0x98) and waits 2 s for `D2H_DEV_D3_ACK`.
On the phone the ACK never came and every suspend failed with -EIO (also
on the D21, where iPhOmarchy unloads the driver). The firmware never even
read the word (it stayed 1); doorbell 0, doorbell 1 and DEVICE_WAKE high
changed nothing. Firmware 13.10.688.4 reports shared flags `0x70010007`
(protocol 7), flags2 `0x40102001`, PCIe core rev 23.

**What iOS does** (iOS 16.7.16 kernelcache,
`com.apple.driver.AppleBCMWLANBusInterfacePCIe`, read statically with
`tools/re/kc.py`; facts only, no code taken):

- *Device wake mode*, chosen when the IPC is created
  (`createFirmwarePCIeIPC`): shared flag 0x20000000 means the firmware
  can do out-of-band device wake (the GPIO), 0x40000000 in-band deep
  sleep. With in-band available and no `wlan.pcie.oobdw` boot-arg, iOS
  uses **in-band** and never drives the DEVICE_WAKE GPIO. Our firmware
  sets both, so iOS runs it in-band.
- *Host capabilities*: iOS writes a word at **shared + 0x54** (after
  flags2 at 0x50): the protocol version, 0x400 (host ready, when the
  firmware has `HOSTRDY_DB1`), 0x1000 | 0x2000 (no out-of-band, in-band
  device wake), plus optional bits (0x20000 extended trap data, 0x800
  doorbell-0 timestamps, ...). brcmfmac wrote nothing there.
- *Mailbox data* is not written to shared memory: iOS queues it as a
  message of type **0x23** (H2D_MAILBOX_DATA: common header, data at +8)
  on the **control submit ring** (40-byte items) and rings doorbell 0
  ("DoorbellMBX"; the value written is a timestamp). The device's
  mailbox data arrives as type **0x24** (D2H_MAILBOX_DATA: data at +0xc)
  on the control complete ring, counted per bit: 0x1 D3 ACK, 0x2 deep
  sleep enter request, 0x4 deep sleep exit, 0x8 host sleep exit ACK
  (in-band only), 0x10000000 firmware halt.
- *Deep sleep request* (0x2): in-band, iOS answers DS_ACK (0x2) on the
  ring only when it does not hold the device awake; while it does
  (`retainCTS`), it does not answer at all. It never NAKs in-band.
- *Suspend* (`setPowerStateGatedAMFM`): `retainCTS` (in-band: if the
  device sleeps, send 0x40 DS_DEVICE_WAKE on the ring and wait for the
  deep sleep exit, else nothing), then D3_INFORM (0x1) on the ring and
  doorbell 0, then wait up to 1 s for the D3 ACK ("D3 ack timed out"
  otherwise), then release.
- *Resume* (`setPowerStateGated`): D0_INFORM (0x10) queued on the ring,
  then **doorbell 1** (PCIe core 0x144, "host ready") with a timestamp;
  the firmware answers 0x8.

**What the firmware does** (RTE image disassembled at its load address
0x170000; ROM parts unseen): its H2D control dispatcher sends type 0x23 to
the mailbox handler with the word at +8. Bit 0 (D3_INFORM) is acted on
only through its in-band deep sleep state machine; with in-band off it is
just logged, which is what happened under brcmfmac. In-band, a message
that arrives while the device is in deep sleep and is not a device wake
request makes it halt on purpose (seen: `TRAP 4 ... dfar 0` right after a
DS_ACK and an ioctl), and so does a DS_NAK.

**On the phone**, with the host capabilities set to 0x3407 and mailbox
data on the rings: the firmware asked for deep sleep at once (0x2); left
unanswered, it stayed awake and Wi-Fi worked. D3_INFORM was acknowledged
in 3 ms (console: `pciedev_ds_enter_host_sleep_pend`,
`pciedev_ds_ack_host_sleep`); D0_INFORM plus doorbell 1 brought it back
with 0x8, and scans worked. DEVICE_WAKE low or high made no difference.

**The fix: kernel patch 0021** (`kernel/android-patches/`), for the
BCM4357 only (the chip only Apple uses) and only when the firmware
advertises in-band deep sleep:

- msgbuf sends and parses the mailbox messages (types 0x23/0x24); the
  device's data reaches the PCIe bus code through a new `rx_mb_data` bus
  operation; the PCIe code writes the host capabilities (0x3407) and
  sends its mailbox data on the ring;
- deep sleep requests are left unanswered (0022 answers them, see the
  next section): the device stays awake while the host is up. The
  chip stays awake while the host is up, as before (with the old code
  the firmware never asked);
- resume: D0_INFORM, host ready, then wait for 0x8 before traffic
  resumes; without it the existing cold restart runs;
- DEVICE_WAKE stays as the pwrctrl driver leaves it (low, the J172
  sequence): iOS does not drive it in this mode, so no pwrctrl change.

Tested as a module built from the patched tree on the build-machine
images (2026-11-28): four s2idle cycles in a row with the 15 s
`pw-s2wake` timer (three with Wi-Fi on in Android, one with it off),
`suspend_stats` success each time, no brcmfmac message at all during
suspend and resume (no firmware reload), the same `wlan0` (ifindex
unchanged), Android's Wi-Fi still enabled and a scan listing networks
right after each resume. Reconnection after resume is untested (no saved
network on the phone). The earlier fallback (suspend without the ACK,
cold restart on resume) is no longer needed and was not kept.

(Since: suspend while connected was tested the same evening, see the end
of "Runtime deep sleep", and with 0023/0024 the link is kept over suspend,
see "Wake on WLAN". The build has carried 0021 since 2026-11-29:
`docs/POWER.md`, "Standby: alarms, autosuspend, the floor".)

## Runtime deep sleep (2026-11-28, kernel patch 0022)

**What iOS does in addition** (same kext): on a deep sleep exit note
(0x4) it marks the device awake and sends **DS_ACTIVE (0x20)** on the
control ring. Without that confirmation our firmware never asked for deep
sleep again after its first host-initiated wake (seen on the phone). It
answers a request (0x2) at once when nothing holds the device awake
(`retainCTS` count 0), and otherwise when the last holder lets go; before
any message to a sleeping device it sends DS_DEVICE_WAKE (0x40) and waits
for the exit (1 s, then it rings the doorbell again: "FW Failed to
respond with DS Exit - hit doorbell").

**Kernel patch 0022**, on top of 0021:

- every ring post in msgbuf is bracketed by two new bus operations,
  `hold_awake` and `release_awake`; the PCIe side counts the holders.
  Holding a sleeping device sends 0x40 and waits for the exit. That is
  done in process context only: ioctls (held until their response), the
  TX work, flow ring creation and deletion, and suspend;
- the interrupt thread never waits (the exit arrives through it): its
  buffer posts succeed only while the device is awake, are skipped
  otherwise and made at the end of the pass, after a device-initiated
  exit. The pass holds an awake device, so a request answered in it
  cannot strand the posts that follow;
- the acknowledgement and the wake request go out under one spinlock, so
  they keep their order on the control ring; ringing a doorbell while the
  device sleeps warns once;
- no exit within 500 ms: one more doorbell, then -EIO to the caller;
- suspend wakes a sleeping device before D3_INFORM; resume starts awake;
- `/sys/bus/pci/devices/0000:01:00.0/deep_sleep`: state, holders,
  entries, exits, host wakes, wake latency, time asleep.

**On the phone** (module built from the tree, screen off, not associated):

- after loading, the firmware asked to sleep within seconds and stayed
  asleep: over each 60 s idle window `asleep_ms` grew by the full 62 s,
  with no exit;
- a host wake (0x40 to 0x4) takes 1.1-1.9 ms on average, 3.1 ms at most;
- three scans: 30 device-initiated exits and 8 host wakes, the scans
  listed networks each time; the firmware went back to sleep after each;
- three s2idle cycles, each started with the device asleep: suspend woke
  it, D3 was acknowledged, resume was hot (same `wlan0`, Wi-Fi on in
  Android, scans right after);
- no firmware trap, no warning, no wake failure in about 20 minutes and
  four loads of the module;
- battery current with `charge_behaviour` = `force-discharge`, 60 s
  averages after 30 s of settling, alternating 0021 (deep sleep never
  entered) and 0022: 284/292, 288/282, 283/278 mA, so 285 against 284 mA,
  no difference above the noise. Not associated, the radio is off between
  Android's scans (`mpc`) and the chip draws little either way; the
  saving is expected while associated (PCIe and backplane idle between
  beacons).
- **Associated** (5 GHz 802.11ac, -47 dBm, link 585 Mbps; same method,
  the screen woken for the reconnect after each module swap, then off):
  0021 282/282/281/279 mA, 0022 278/257/266/259 mA, so **281 against
  265 mA: deep sleep saves about 16 mA** (6 % of the idle phone) while
  connected. In each 0022 window the chip slept about 95 s of the 90-100 s
  and entered deep sleep about 220-260 times (between beacons).
- Traffic with deep sleep on: ping to the router 20/20, 3.4 ms average
  (8.7 ms at most); a 50 MB download in 1.09 s (46 MB/s). No wake failure.
- Suspend while connected: 3 of 3 with a hot resume, but the link is down
  afterwards: without WoWLAN configured (Android sets none), brcmfmac's
  `brcmf_cfg80211_suspend` takes every connected interface down on
  purpose (`brcmf_link_down`). Android does not auto-join while the screen
  is off; with the screen on it reconnected in 4 s and ping worked.
  Staying associated across suspend needs WoWLAN: see the next section.

## Wake on WLAN (2026-11-29, kernel patches 0023, 0024)

**What iOS does** (iOS 16.7.16 `AppleBCMWLANCore` and
`AppleBCMWLANBusInterfacePCIe`, static reading; facts only):

- It never uses the firmware's `wowl` iovar, and our firmware has none
  (`brcmf_feat_attach`: WOWL feature 0, even with `wowl_supported` set).
  Its "WoW associated" sleep (`configureWoWEntry`,
  `configureAssociatedSleepEntryParams`, `configurePktFilters`) keeps the
  chip associated in power save and programs: power save mode,
  `lq_max_bcn_thresh`, `nolinkup` (link-up filtering), extended DTIM and
  PM period/percent, keepalives (`mkeep_alive`, TCP keepalive offload),
  ARP and ND offload (`arpoe`, `arp_ol`, `arp_hostip`, `ndoe`,
  `nd_hostip`), packet filters (`pkt_filter_add`/`enable`/`mode`/
  `ports`: unicast IPv4 and IPv6, magic packet, EAPOL, ICMP) and an event
  mask for associated sleep. Packets that pass wake the host; the wake
  reason comes back as a "wake packet" bit in the RX completion header and
  `bus:wakeup_data`.
- The `uart4/wlan` node's interrupt (AP GPIO 16) is the time sync engine's
  ("Timestamp interrupt supported", "BCMWLAN TimeSyncEngine FW Failed
  Toggling GPIO Line"), not a host wake. The PCIe kext's `wakeupHost` is a
  debug path that makes the firmware trap to force a wake. On the phone
  the line sat at 0 and never moved, in D0 or in D3, pings included. The
  PCIe kexts have no PME or WAKE# handling for this port (`L2_WAKE` is
  only an LTSSM state name).

**Why the first attempts failed:**

- Without triggers, cfg80211 itself disconnects every interface at
  suspend (`wiphy_suspend`: no `wowlan_config` means `cfg80211_leave_all`).
- With the device in D3 nothing can wake the host: the PCIe power domain
  `ps_pcie` is powered off in every s2idle (its genpd idle-state usage went
  from 0 to 1 over one plain suspend), the device in D3hot cannot signal,
  and the GPIO above is not a wake line.
- With the device left in D0 but the domain still going off, the phone
  reset without a panic during s2idle (2026-11-28, 23:5x): a running
  device below a powered-off root complex. With the domain kept on, the
  same suspend was clean.
- `enable_irq_wake()` fails on the Wi-Fi MSI ("cannot wake the system on
  interrupt": the PCI-MSI irqchip has no wake support), so the interrupt
  is not kept enabled by the usual route.
- With every interrupt waking the system, the phone woke 0.2-0.6 s into
  each suspend: in-band deep sleep requests and broadcast traffic.
- (A test module's static `wiphy->wowlan` was `kfree()`d by
  `brcmf_free_wiphy()` at unload: the panic of 2026-11-28 20:5x. The
  patch allocates it.)

**Patch 0023** (`pmdomain: apple`): `apple,active-wakeup` sets genpd's
`GENPD_FLAG_ACTIVE_WAKEUP` on a PMGR domain; `ps_pcie` gets it in
`t8015-pmgr.dtsi`. The domain then stays on over suspend when a device
below it is armed for wakeup (genpd's wakeup path), and goes off as before
otherwise. Kernel image change (built-in driver and DT).

**Patch 0024** (brcmfmac), WoWLAN "any" for firmware without `wowl`,
modelled on iOS:

- advertised for the in-band deep sleep BCM4357 and **enabled by default**
  (`wiphy->wowlan_config` = any; `iw phy <phy> wowlan disable` turns it
  off): Android sets no triggers (its wpa_supplicant template comes from
  the APEX and has no `wowlan_triggers`), so no Android change is needed;
- suspend: PM_MAX, brcmfmac's keepalive, a packet filter that forwards only
  unicast frames (ARP and ND offload answer the rest), all undone on resume;
- the device stays in D0 (`pci_save_state()`), marked as a wakeup device
  (keeps `ps_pcie` on, 0023). Its interrupt is requested with
  `IRQF_NO_SUSPEND`; while the system sleeps the interrupt thread answers
  deep sleep handshakes itself and calls `pm_wakeup_dev_event()` for
  anything else, which stays on the rings for resume;
- with WoWLAN disabled the D3 path (0021/0022) is unchanged; the
  always-enabled handler returns at once while the device is in D3.

**On the phone** (the build's kernel with `no_console_suspend`, modules
swapped; the running kernel lacks 0023, so the test module set the genpd
flag itself; associated, 5 GHz):

- 3 of 3 suspends woken by a ping from the Mac about 15 s in: first reply
  after 0.13-0.37 s, link up, ping answered right after; idle suspends ran
  the full 60 s timer when no unicast traffic came (other runs were woken
  by unicast IPv6 or ARP from the network, or by an ioctl issued during
  suspend);
- suspended current (force-discharge, `charge_counter` over the suspend):
  221 and 222 mA with wake on WLAN (associated, 120 s each, no wake)
  against 227 and 224 mA without (disconnected at suspend, D3): **no
  cost** to staying associated;
- with WoWLAN disabled: plain D3 suspend and hot resume as before;
- no reset in 25 suspends on that boot; the one warning (an unbalanced
  `disable_irq_wake`) came from an intermediate test module, not the patch.

(Since, with the build of 2026-11-29, which has 0021-0024 in its own
kernel and modules: a ping from the Mac during s2idle woke the phone,
first reply 0.3 s (`docs/POWER.md`, "Standby: alarms, autosuspend, the
floor"). In a test boot with CPU deep idle the same day, Wi-Fi stayed
associated through seven suspends and passed traffic afterwards
(`docs/POWER.md`, "CPU deep idle").)

Not done, still open on 2026-12-07: iOS's finer filters (magic packet,
ports, ICMP), its event mask and extended DTIM; the wake reason is not
reported to cfg80211.

## Firmware

### Which files iOS uses

iOS 16 moved the Broadcom driver into a DriverKit extension. The files are in
the iOS root filesystem, not in `/usr/share/firmware/wifi/` any more:

```
/System/Library/DriverExtensions/com.apple.DriverKit-AppleBCMWLAN.dext/Firmware/C-4357__s-B1/
```

For `herculesk` (iOS 16.7.16, the IPSW Orchard's recipe pins):

| File | What | brcmfmac name |
| --- | --- | --- |
| `herculesk.trx` (977677 bytes, sha256 `ded920eb…`) | firmware (raw image, no TRX header) | `brcm/brcmfmac4357-pcie.apple,herculesk.bin` |
| `herculesk.clmb` (8101 bytes, `7780b404…`) | regulatory (CLM) blob | `...apple,herculesk.clm_blob` |
| `herculesk.txcb` (630 bytes, `5196b4f4…`) | TX power cap blob | `...apple,herculesk.txcap_blob` |
| `P-herculesk_M-GINS_V-m__m-{4.3,5.1,5.3}.txt` | NVRAM, Murata (the three are identical, `boardtype=0x081b`) | `...apple,herculesk-GINS-m-<rev>.txt` |
| `P-herculesk_M-GINS_V-u__m-{4.3,5.1,6.1}.txt` | NVRAM, USI (identical, `boardtype=0x0824`) | `...apple,herculesk-GINS-u-<rev>.txt` |

The folder also has `herculese` files (another board); the D221 ADT names
`herculesk`. `PlatformConfig/iOS/herculesk-PlatformConfig.plist` only sets
ring sizes (256 each). The NVRAM files hold no MAC address and no unit
calibration; those come from SysCfg (`WMac`, `WCAL`) at run time. The dext
logs "NO WCAL is programmed!" when the calibration is missing and uploads it
with `calload`, the same iovar brcmfmac uses for `brcm,cal-blob`.

The phone runs iOS 16.1.1, which also uses the dext (its kernelcache
mentions "AppleBCMWLAN Dext"), so the phone has the same folder. Whether its
`herculesk.trx` is an older version is not known (we only have 16.1.1's
kernelcache, not its root filesystem). We use the pinned 16.7.16 files:
reproducible, hash-checked, and the version the iPhone 8 Plus runs.

### Getting them at build time

Orchard's D221 recipe (`devices/d221/firmware.json`) already has these
outputs, with the same hashes as above. At our pinned `ORCHARD_COMMIT`
(`50d3172f`) it has `.bin`, `.clm_blob`, `.txcap_blob`, `GINS-m-5.3.txt` and
`GINS-u-6.1.txt`; Orchard's main has all six NVRAM names. The inputs are
`{"rootfs": path}`: Orchard's reader (`src/orchard/apple/remote_ipsw.py`
`Ipsw.system_file()`, with `udif.py` and `apfs.py`, all at our pinned commit)
reads only the chunks of the IPSW's root DMG that hold these files, over HTTP
range requests, instead of the 4.7 GB image
([Orchard docs/firmware-recipes.md](https://github.com/OrchardLinux/orchard/blob/main/docs/firmware-recipes.md)).

(Done on 2026-11-26: the script is `scripts/host/brcm-firmware.py`, see
"Implemented". It differs from the list below in one point: snowcastle
0015 keeps the files out of the boot ramdisk, they are in `vendor.img`
only.)

`scripts/host/touch-firmware.py` runs the same recipe but only reads
`{"zip": member}` inputs. A Wi-Fi variant (or a generalised script) needs:

- outputs whose destination contains `brcm/brcmfmac4357-pcie.apple,herculesk`;
- `{"rootfs": path}` inputs through Orchard's `Ipsw(url, size).system_file()`;
- **one extra file** that no recipe makes: the NVRAM under the name brcmfmac
  asks for when it reads no OTP, `brcm/brcmfmac4357-pcie.apple,herculesk.txt`
  (a copy of the unit's module NVRAM, see "Open questions");
- output to `firmware/brcm/` (git-ignored); the build's TOOLS step copies it
  to snowcastle's `prebuilts/firmware/brcm/`, which `device.mk` copies
  recursively (`find-copy-subdir-files`) into `vendor.img` and the boot
  ramdisk as `/vendor/firmware/brcm/`, already on ueventd's firmware list
  (snowcastle 0006).

These are Apple's files: they stay out of git, and images that contain them
must never be published (as for touch and GPU firmware).

The fallback, if the range reader fails: `scripts/host/ios-dyld.py fetch-os`
already downloads the whole OS DMG to `.cache/ios/os.dmg`; on macOS
`hdiutil attach -readonly` opens it (that is how the table above was
checked); on Linux apfs-fuse or blacktop's `ipsw extract --files` can. Or the
phone's own copy at boot, as snowcastle does for D11 (`generate_firmware`
already mounts the iOS root volume on D22/D221), at the cost of a firmware
request that can race the module load.

## Android side

What snowcastle and `device/mainline/common` already give us (read in
`/Volumes/xdroid-kbuild/snowcastle` and `mainline-common`):

- `BOARD_WPA_SUPPLICANT_DRIVER := NL80211`, `BOARD_HOSTAPD_DRIVER := NL80211`,
  `WPA_SUPPLICANT_VERSION := VER_0_8_X`; wpa_supplicant and hostapd in the
  `com.android.hardware.wpa_supplicant` APEX with its default config
  (`TARGET_HOSTAPD_AND_WPA_SUPPLICANT_FORM ?= apex-aosp`).
- `android.hardware.wifi.prebuilt.xml`, `wireless-regdb`, the
  `/data/vendor/wifi/wpa/sockets` directories, and the
  `MainlineGenericWifiOverlay` (5 GHz on; connected/P2P/AP MAC randomization
  marked unsupported).
- **No Wi-Fi vendor HAL.** That is allowed: AOSP says the vendor HAL "is
  optional (not required) for infrastructure Station (STA) and Soft AP (SAP)
  modes"; only Wi-Fi Aware and RTT need it
  ([source.android.com, Wi-Fi HAL](https://source.android.com/docs/core/connect/wifi-hal)).
  The framework then talks nl80211 through wificond and wpa_supplicant on
  `wlan0`, which is the name brcmfmac gives the interface.
- Modules: every kernel module goes into `vendor_dlkm`, and ueventd loads
  them by modalias (`modalias_handling enabled`); the log above shows it
  already trying the Wi-Fi's alias. brcmfmac then loads `brcmfmac-wcc` by
  `request_module` (Android's `/proc/sys/kernel/modprobe` points at
  `/vendor/bin/modprobe_kernel`).
- Firmware requests are async in brcmfmac, served by ueventd from
  `/vendor/firmware/` (and the preboot folder first).
- MAC address: brcmfmac takes `local-mac-address` from the DT when it is
  valid; m1n1 fills it from the ADT once the `wifi0` alias exists (it
  does since kernel patch 0013). Android randomizes the MAC per network on
  top of that.
- Country: Android sets it through nl80211; `brcm,ccode-map-trivial` (already
  in our node) maps the ISO code straight to the firmware's.

Nothing in snowcastle needs to change for a first test beyond shipping the
firmware files. Later: a `config_wifi_softap...`/hotspot check (AP mode fails
on the A10 iPhone), and suspend (see risks).

(State on 2026-12-07: station mode works with nothing changed on the
Android side but the firmware files and snowcastle 0015. Suspend is done
in the kernel, patches 0021-0024, again with no Android change. The
hotspot check has not been made: no test of AP mode is recorded.)

## Open questions

State on 2026-12-07: 1 is open, 2 is answered (no) with its consequence
open, 3 and 4 are answered, 5 has not been needed.

1. **Murata or USI?** Still open. The build takes Murata's NVRAM
   (`BRCM_MODULE_VENDOR=murata`, the default) and Wi-Fi works with it,
   which does not show which module the unit has.
   With the OTP read skipped, brcmfmac cannot tell which
   module this unit has, and the two NVRAMs differ (board type, PA
   parameters). Ways to find out, without touching the iOS kernel:
   iOS user space on the jailbroken phone (`ioreg -l` on the AppleBCMWLAN
   objects, or the dext's log while Wi-Fi starts); static RE of the dext's
   `readOTP`/`parseOTP` (it reads the OTP from the host, "ChipOTP"), on the
   Mac; or a safe OTP read in Linux. bcmdhd reads the OTP shadow from the
   **GCI core** when ChipCommon's revision is 49 or later (not 51), because
   ChipCommon only maps 8 kbit (`dhdpcie_cc_nvmshadow` in bcmdhd's
   `dhd_pcie.c`); brcmfmac does that for the 4377/4378 at GCI + 0x1120. The
   4357's offset there is not known, and a wrong read may reset the SoC as
   ChipCommon 0x8c0 did on the D21.
2. **Is `WCAL` in the live ADT on our boot path?** The IPSW template only has
   the string `syscfg/WCAL`. Orchard's D21 run loaded "calibration blobs" via
   m1n1, and our touch calibration (also SysCfg data) arrives through m1n1
   the same way, so iBoot most likely fills it. m1n1 prints
   `ADT: Failed to get wifi-calibration-msf` if not; then brcmfmac would run
   uncalibrated (A10: repeated firmware traps) and the A10 port's SysCfg ->
   NVMEM path (`CONFIG_NVMEM_LAYOUT_APPLE_SYSCFG`) is the fallback.
   **Answered (boot logs since 2026-11-28): no.** m1n1 prints that line
   in every boot, so brcmfmac runs without `brcm,cal-blob`. The repeated
   traps of the A10 did not show (see "First boot"), and everything
   measured in this note was measured without the calibration. Still
   open: why the property is missing on this boot path, and whether the
   NVMEM fallback is worth doing. It has not been tried.
3. **Chip revision ID** for B1: the Orchard patch matches every revision
   (mask 0xFFFFFFFF), so it does not matter for loading; the first boot
   prints it. **Answered (2026-11-28):** brcmfmac reports `BCM4357/4`,
   revision 4.
4. **DEVICE_WAKE:** answered (2026-11-28): not the cause. The D3 request
   needs the firmware's in-band deep sleep mode, in which iOS does not
   drive DEVICE_WAKE (see "Suspend: the D3 handshake"). The J172 sequence
   (DEVICE_WAKE low) stays.
5. Whether the phone's iOS 16.1.1 firmware differs from 16.7.16's (only
   matters if the 16.7.16 files misbehave). Not looked at: the 16.7.16
   files work.

## Plan

This is the plan as written on 2026-11-26, kept as the record. Steps 1 to
3 were done that day, as "Implemented" describes; step 4 ran on
2026-11-28 (see "First boot"). Notes in brackets say where the result
differs from the plan.

### 1. Kernel (`kernel/android-patches/`, or a newer `ANDROID_LINUX_COMMIT`)

OrchardLinux/linux main already carries the BCM4357 patch (`837d69f`, merged
2026-11-26) and, per Orchard PR #251, the T8015 DART. Either move
`ANDROID_LINUX_COMMIT` to that main (and rebase our ten Android patches), or
take the two patches into `kernel/android-patches/` as 0011/0012. The second
is the smaller step. [Done the second way.]

- **0011 T8015 DART.** Before taking it, check its offsets against iOS's
  `AppleT8015DART` in `.cache/ios/kernelcache.macho` (project rule: derive
  from iOS first). [Not done: the patch was taken unchanged, with the
  offsets tested on the D21, and it works here since 2026-11-28.] It must
  include the T8015 branch of
  `apple_dart_reload_configuration()`: our H9P driver calls that for port 3
  (`apple,manual-availability-iommu`), and today it returns `-EOPNOTSUPP` for
  any DART that is not S5L8960X, which would stop the port. Only the two
  `apcie` DARTs use `apple,t8015-dart` in our DT, so nothing else changes.
- **0012 brcmfmac BCM4357**, as described above (IDs, RAM base 0x170000,
  `WCC_SEED`, no OTP read, firmware `brcmfmac4357-pcie`).
- **0013 D221 DT** (`t8015-d221.dts`): `brcm,board-type = "apple,herculesk"`
  in `wifi0`, and `wifi0 = &wifi0;` in `aliases` (in `t8015-x.dtsi` next to
  `touchscreen0`, or in the board file) so m1n1 copies the MAC address and
  the calibration blob.
- Config: nothing new is required. Optional for the first test:
  `CONFIG_BRCMDBG=y` (then `brcmfmac.debug=0x...`).
- Later, only if needed: host-wake GPIO 16. (DEVICE_WAKE: not needed, see
  "Suspend: the D3 handshake".) [GPIO 16 is not a host wake either: see
  "Wake on WLAN".]

### 2. Firmware recipe

[Done as `scripts/host/brcm-firmware.py`, shared with Bluetooth.]

`scripts/host/wifi-firmware.py` (or touch-firmware.py generalised), as in
"Getting them at build time": Orchard's recipe outputs for
`brcmfmac4357-pcie.apple,herculesk`, hash-checked, plus
`brcmfmac4357-pcie.apple,herculesk.txt` as a copy of the module NVRAM chosen
once open question 1 is answered (until then `GINS-m-5.3`, as the D21 does,
and say so in the log). `build-lineage.sh`'s TOOLS step runs it and copies
`firmware/brcm/` into `prebuilts/firmware/brcm/`.

### 3. Android

Nothing for STA. Rebuild, then copy the new payload, `vendor.img` and
`vendor_dlkm.img` through iOS (docs/ANDROID-BUILD.md; `android-update.sh`
cannot replace `vendor_dlkm.img`):

```
scripts/build/build-bootchain.sh
STEP_SYNC=0 scripts/build/build-lineage.sh
```

### 4. First test, on the serial console

[Run on 2026-11-28. What the logs show against the list below is under
"First boot": the calibration item failed, and the log has no CLM version
line (it reports the TxCap blob loaded). The other items hold.]

```
dmesg | grep -i -E 'dart|h9p|0000:01:00|brcmf|ieee80211'
ls /sys/class/net
cat /sys/firmware/devicetree/base/soc/pcie@610000000/pci@3,0/wifi@0,0/brcm,board-type
ls -l /sys/firmware/devicetree/base/soc/pcie@610000000/pci@3,0/wifi@0,0/brcm,cal-blob
cmd wifi set-wifi-enabled enabled
cmd wifi start-scan; sleep 5; cmd wifi list-scan-results
cmd wifi connect-network <ssid> wpa2 <passphrase>
cmd wifi status
ping -c 3 8.8.8.8
```

Success looks like:

- no `translation setup ... failed` and no `blocking DMA` for
  `604008000.iommu`;
- brcmfmac requests `brcm/brcmfmac4357-pcie.apple,herculesk.bin` (and
  `.txt`, `.clm_blob`, `.txcap_blob`), then
  `brcmf_c_preinit_dcmds: Firmware: BCM4357/<rev> wl0: ... 13.10.688.4...`
  and a CLM version line;
- `brcm,cal-blob` exists in the DT (size only; never copy its bytes into
  notes) and no "calload" error;
- `wlan0` exists, a scan lists networks, the connection gets an address,
  ping answers;
- no `firmware has halted`/`TRAP` in the next minutes (A10 lesson: an
  interface alone is not success).

### Main risks

Written on 2026-11-26; the state on 2026-12-07 is added to each.

- **The DART patch is new** (one boot on one D21) and ours has to fit our
  tree's own S5L8960X/manual-availability changes. If it is wrong, PCIe DMA
  for Wi-Fi stays blocked; NVMe does not go through this DART (it uses SART),
  so storage is not at stake. Did not happen: it applies and Wi-Fi DMA
  works since 2026-11-28.
- **Wrong NVRAM** (Murata vs USI): the chip works but with the other module's
  RF parameters; possibly worse range or TX power outside the intended
  limits. Settle open question 1 before daily use. Still open.
- **OTP read resets the SoC:** never enable a 4357 OTP read at ChipCommon
  0x8c0; any other attempt is a risky experiment on a phone that runs tests.
  Still holds; no OTP read is recorded.
- **Calibration missing** on our boot path: repeated firmware traps. The
  calibration is missing (open question 2), the traps did not come. What
  the missing calibration costs in range or transmit power is not
  measured.
- **Suspend:** solved by kernel patch 0021 (in-band deep sleep, mailbox
  data on the control rings); before it, brcmfmac's D3 request was never
  answered and every suspend aborted.
- **AP mode/hotspot** is untested on A11 and broken on the A10 iPhone; it
  froze the A10 system once. Still untested here.
- **Firmware race** if the files come from the phone instead of the images
  (the touch firmware lesson); build-time files avoid it.
