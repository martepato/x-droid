# Bluetooth

**Status (2026-12-07):** in the build, not confirmed on the phone. The
UART and Bluetooth device-tree nodes (kernel patch 0014), the `btbcm`
address entry (0015) and the firmware step are in the build since
2026-11-26 ([Implemented](#implemented-2026-11-26)). No test of Bluetooth
under Android is recorded: nothing in these notes shows it turned on,
scanning or paired, and the checks under [First test](#first-test) were
not written up. The serial logs do show the kernel half coming up at
every boot since 2026-11-28: the UART, `hci0`, and the Patchram loaded
from the build's file
([What the boot logs show](#what-the-boot-logs-show-2026-11-28)). Open:
everything above the kernel (the HAL taking `hci0`, pairing, audio),
whether `hci0` carries the unit's address, which module vendor this unit
has, calibration and the regulatory table, and host wake
([Open questions](#open-questions)).

Before these patches Bluetooth could not work: Android's Bluetooth HAL is
in the image and running, but the kernel had no `hci0` for it because the
device tree had no node for the Bluetooth UART. `docs/POWER.md` noted on
2026-11-26 that the Bluetooth app crashed now and then. The kernel driver
(`hci_uart` + `hci_bcm`), the m1n1 code that passes calibration and the
device address, and the Android HAL already existed; the UART node, the
Bluetooth node, one `btbcm` table entry and a firmware step were added.

The chip is shared with Wi-Fi (`docs/WIFI.md` covers that side). See
[What Bluetooth shares with Wi-Fi](#what-bluetooth-shares-with-wi-fi).

## Implemented (2026-11-26)

Done on 2026-11-26; compiled on the Mac, never booted that day. (Booted
since: see [What the boot logs show](#what-the-boot-logs-show-2026-11-28).)

- **Kernel** (`kernel/android-patches/`, README there):
  - 0014 device tree: `serial1: serial@22e604000` in `t8015.dtsi`
    (`"apple,t8015-uart", "apple,t8010-uart", "apple,s5l-uart"`, AIC 283,
    `clkref`, `ps_uart1`, disabled); in `t8015-d221.dts` the pin group
    `APPLE_PINMUX(211..214, 1)`, `&serial1` with `uart-has-rtscts`, and
    the child `bluetooth` (`"apple,d221-bcm4357b1-bt", "brcm,bcm4345c5"`,
    `current-speed = <115200>`, `max-speed = <3000000>`,
    `shutdown-gpios = <&smc_gpio 9 GPIO_ACTIVE_HIGH>`,
    `device-wakeup-gpios = <&pinctrl_ap 2 GPIO_ACTIVE_HIGH>`), plus the
    aliases `serial1` (so it is `ttySAC1`) and `bluetooth0` (for m1n1). The
    ADT check behind the pins: uart1 names TX 211 and RTS 213, uart4 TX 215
    and RTS 217, and no ADT function uses 212 or 214; RX 212/CTS 214 stay
    inferred.
  - 0015 `btbcm`: 43:47:B1:00:1F:AC (the Patchram's default address) is
    marked invalid, so `hci_bcm` uses m1n1's `local-bd-address`.
  - No `hci_bcm` C change: the `brcm,bcm4345c5` fallback matches.
  - Compile check (Mac, LLVM, the Android build's `.config`, also `W=1`):
    `btbcm.o`, `hci_bcm.o` and `t8015-d221.dtb` build without errors or
    new warnings; the dtb has both aliases and the node.
- **Firmware:** `scripts/host/brcm-firmware.py` (shared with Wi-Fi) reads
  `/usr/sbin/BlueTool` out of the pinned IPSW's root filesystem (Orchard's
  range reader, or `--dmg .cache/ios/os.dmg`), checks it against
  `BRCM_BLUETOOL_SHA256`, cuts out both Hercules Patchram streams with
  Orchard's `bluetool-hcd@1` step, checks them against
  `BRCM_BT_HCD_MURATA_SHA256`/`_USI_SHA256` (`pins.env`, the hashes in the
  table below), and writes `firmware/brcm/BCM.apple,d221-MUR.hcd`,
  `-USI.hcd` and `BCM.apple,d221.hcd`, the name `btbcm` asks for, a copy
  of `BRCM_MODULE_VENDOR`'s (`murata` by default; set it to `usi` for a USI
  module, the same setting picks the Wi-Fi NVRAM). Tested on the Mac: the
  hashes match.
- **Build:** the TOOLS step copies them into snowcastle's
  `prebuilts/firmware/brcm/`, i.e. `/vendor/firmware/brcm/` in `vendor.img`
  (snowcastle 0015 keeps them out of the ramdisks; `hci_uart` loads from
  `vendor_dlkm`). Apple's code: images built with it must never be
  published.
- Nothing on the Android side: the default AIDL HAL is in the image.

### First test

Build and install exactly as in `docs/WIFI.md`, "First test" (one build
carries both): `STEP_SYNC=0 scripts/build/build-lineage.sh` on the build
machine, then `vendor.img` and `vendor_dlkm.img` through iOS and
`MODE=android scripts/host/boot.sh`. Then on the serial console:

```
dmesg | grep -i -E 'bluetooth|hci|bcm|serial@22e604000|ttySAC1'
lsmod | grep -E 'hci_uart|btbcm|bluetooth|rfkill'
ls /sys/bus/serial/devices /sys/class/bluetooth
ls /sys/firmware/devicetree/base/soc/serial@22e604000/bluetooth
cat /sys/kernel/debug/bluetooth/hci0/identity /sys/kernel/debug/bluetooth/hci0/hci_version
logcat -d | grep -i -E 'android.hardware.bluetooth|hci interface|bt_hci'
cmd bluetooth_manager enable; sleep 3; dumpsys bluetooth_manager | head -40
```

Success: `BCM 'brcm/BCM.apple,d221.hcd' Patch`, the local name
`BCM4357B1 Olympic Hercules-E Murata` (or `USI`), `hci0` with the unit's
address (not 43:47:B1:00:1F:AC; the device-tree node has
`local-bd-address`), and the HAL reporting the interface ready. Failure
signs are under "First test" in the plan below.

### What the boot logs show (2026-11-28)

No session note was written for a Bluetooth test. What follows is read
from the serial logs (`logs/`, not in git). They hold kernel and init
messages, no logcat and nothing typed over adb.

The first boot with the patches is
`logs/console-20261128-000752-android.log` (2026-11-28, 00:07). It and
every later boot of 2026-11-28 and 2026-11-29 that reached the kernel (25
logs) have the same lines:

- m1n1 prints `ADT: Failed to get bluetooth-taurus-calibration-bf.
  Replaced module?`. It looks for two properties and prints such a line
  for each one it does not find; there is none for
  `bluetooth-taurus-calibration`, so that one was found and copied
  (inferred from m1n1's code; `brcm,taurus-cal-blob` was not read on the
  phone).
- `22e604000.serial: ttySAC1 ... is a APPLE S5L`, and `hci_uart_bcm`
  binds to the serdev child (dummy regulators for `vbat` and `vddio`).
- `hci0: BCM: chip id 137`, `BCM: features 0x0f`, the controller's own
  name `BCM4347B1`, then `BCM4349B1 (002.002.014) build 0000`. So
  `btbcm`'s table does know this controller, under the name BCM4349B1,
  not as plain "BCM" as "Linux side" below expected.
- It therefore asks for `brcm/BCM4349B1.apple,d221.hcd` and
  `brcm/BCM4349B1.hcd` first, which the build does not have, and then
  loads the build's file: `BCM4349B1 'brcm/BCM.apple,d221.hcd' Patch`.
- 1.3 to 1.5 s later: the name `BCM4357B1 Olympic Hercules-E Murata` and
  `BCM4349B1 (002.002.014) build 1057`. Murata is the file the build
  installs by default; the line says which Patchram loaded, not which
  module the unit has.
- `BCM: Using default device address (43:47:b1:00:1f:ac)`, the
  Patchram's placeholder. That is the line `btbcm` prints for an address
  on its invalid list (kernel patch 0015), after which `hci_bcm` takes
  `local-bd-address` from the device tree. The address `hci0` ended up
  with is not in the logs.
- No `Reset failed`, no timeout and no other error from `hci0`, and no
  BTF complaint about `rfkill` or `bluetooth`, in any of these logs.
- Android starts `vendor.bluetooth-default` as before. Whether the HAL
  got `hci0` is not in these logs.

Against the success list above: the Patchram and the local name are
there; the unit's address and the HAL are not confirmed.

## The hardware (from Apple's device tree)

Source: `DeviceTree.d221ap` from the pinned iOS 16.7.x IPSW (build 20H392),
`.cache/ios/adt.bin`, written by `scripts/host/ios-files.py`. This is the
IPSW copy, so iBoot has not filled in its `syscfg/...` placeholders yet. On
the phone, iBoot puts the unit's own values there before m1n1 runs.

Node `/arm-io/uart1/bluetooth`:

| Property | Value | Meaning |
| --- | --- | --- |
| `compatible` | `bluetooth,n88` | Apple's own name. Nothing in Linux matches it |
| `transport-speed` | `0x2dc6c0` | **3,000,000 baud** |
| `transport-encoding` | 3 | Value not decoded. BlueTool's UART code is H4 (`btuart_tran ... BTUART_H4_RX_STATE...` assert strings) |
| `function-power_enable` | `<&smc-pmu 'pKW4' 'gP09'>` | **BT_REG_ON = SMC PMU GPIO 9** (SMC key `gP09`) |
| `function-bt_wake` | `<&gpio 'GPIO' 2 0x101>` | **BT_WAKE (device wake) = AP GPIO 2**, output |
| `local-mac-address` | `macaddr/btaddr,syscfg/BMac/6,zeroes/6` | Device address from syscfg `BMac` |
| `bluetooth-taurus-calibration` | `syscfg/BCAL` | Per-unit RF calibration |
| `bluetooth-rx-calibration` / `-tx-calibration` | `syscfg/BTRx/0xce`, `syscfg/BTTx/320` | More per-unit calibration |
| `vendor-id` / `product-id` | `0x05ac` / `0x12a0` | Apple |
| `coex` | 2 | Wi-Fi/BT coexistence mode, not decoded |

Parent `/arm-io/uart1`: `compatible = "uart-1,samsung"`,
`reg = 0x2e604000` (Linux `0x2_2e604000`), `interrupts = 0x11b` (**AIC 283**;
uart0 is 282 in our DT), `clock-ids = <0x12c 4>`, the same as uart0. It has
`function-tx` = AP GPIO 211 (`0xd3`) and `function-rts` = AP GPIO 213
(`0xd5`). It has no `no-flow-control` property, which uart0 and uart5 have.
So the link uses **RTS/CTS flow control**. The node also lists SIO DMA
channels (`dma-parent` = `/arm-io/sio/iop-sio-nub/sio-dma`).

The host-wake line goes through the SMC: `/arm-io/smc/iop-smc-nub/smc-pmu`
has `event_name-gpio10 = 'bluetooth'`. For comparison, Wi-Fi is `gpio4` and
NFC is `gpio5`.

The phandles were checked in the same ADT: `0x26` is `/arm-io/gpio` (the AP
pin controller, 223 pins, our `pinctrl_ap`), and `'P'` (0x50) is `smc-pmu`.
Our D221 DT already reads the Wi-Fi's `function-reg_on` (`'gP0e'`) the same
way, as `<&smc_gpio 14>`. That confirms the `gPxx` = SMC GPIO number decoding
(`t8015-d221.dts`, "The BCM4357's REG_ON: SMC PMU GPIO 14").

What iOS does with this (kernelcache `kernelcache.release.iphone10b`, kext
`BTReset`, strings only): `/dev/btpoweroff` drives `function-power_enable`
("BTRegOnOpen: deasserting REG_ON"), and `/dev/btwake` drives
`function-bt_wake`. The UART itself is `AppleSamsungSerial`/`AppleOnboardSerial`.
In user space, `/usr/sbin/BlueTool` loads the firmware and calibration. It
reads the ADT properties `transport-speed`, `transport-encoding`,
`local-mac-address` and `bluetooth-{rx,tx,taurus}-calibration` (all of them
appear as strings in BlueTool).

### Certain vs. inferred

Certain (read directly): the UART, IRQ, address, baud rate, flow control,
BT_REG_ON = SMC GPIO 9, BT_WAKE = AP GPIO 2, host wake = SMC PMU event 10, and
the calibration and address sources.

Inferred:
- **Pin mux.** RX = 212 and CTS = 214 are assumed, with function 1:
  `APPLE_PINMUX(211..214, 1)`. The A10 iPhone 7 uses four consecutive pins
  with function 1 for its uart1 (`t8010-7.dtsi`: 96-99). The ADT names only
  TX and RTS.
- **UART reference clock.** Assumed to be the 24 MHz `clkref`. uart1 has the
  same ADT `clock-ids` as uart0, and our DT already runs serial0 from
  `clkref`.
- **Polarity.** BT_REG_ON and BT_WAKE are assumed active-high. `0x101` is the
  same flag as the Wi-Fi `device_wake` (AP GPIO 40), which our DT drives
  `GPIO_ACTIVE_HIGH`.

### Not PCIe

The BCM4377/4378/4387 in Apple Silicon Macs carry Bluetooth over PCIe
(`hci_bcm4377`). Here only Wi-Fi uses PCIe (`compatible =
"wlan-pcie-uart,bcm4357"` on `/arm-io/uart4/wlan`), and Bluetooth uses UART.
`hci_bcm4377` does not apply. `CONFIG_BT_HCIBCM4377` is off in our config,
which is correct.

## Firmware

The Bluetooth firmware is **not a file in iOS**. In this IPSW there is no
`.hcd`, `/etc/bluetool/` or `/usr/share/firmware/bluetooth/`. The Patchram
streams are **embedded in `/usr/sbin/BlueTool`** (9,760,944 bytes, sha256
`5eec00a4…cbff90`, in the "D22D221OS" system image, which D22 and D221
share). BlueTool also contains the names of the original files, including:

```
BCM4357B1_19.1.282.5153_Hercules_OS_MUR_20210524.hcd
BCM4357B1_19.1.282.5154_Hercules_OS_USI_20210524.hcd
```

and, in the streams' `BRCMcfgD` records, the local names
`BCM4357B1 Olympic Hercules-E Murata` and `... Hercules-E USI`. BlueTool
also has BCM4357B1 streams for Apollo, Pegasus, Yoda and Tuborg modules.

**Why Hercules (inferred, high confidence).** The D221 ADT's Wi-Fi node has
`module-instance = 'herculesk'`, and the Wi-Fi firmware for this phone is
`C-4357__s-B1/herculesk.trx`. That is the same module family.

**Murata or USI is per unit.** The Wi-Fi NVRAM files exist for both
(`P-herculesk_M-GINS_V-m__…` = Murata, `V-u` = USI). BlueTool learns the
vendor from MobileGestalt `WifiVendor` (strings
`MGCopyAnswer kMGQWifiVendor`, `Translating vendor %s`). On Linux, the vendor
is read from the Wi-Fi chip's OTP by brcmfmac. Our unit's vendor is not
known yet. (Still not known on 2026-12-07. On this chip brcmfmac skips
the OTP read, because it resets the SoC, so Linux cannot tell either:
`docs/WIFI.md`, open question 1. The build installs Murata's file unless
`BRCM_MODULE_VENDOR=usi` is set.)

Extracted with a scratch parser here (Write RAM `0xfc4c` records from a
`BRCMcfgS` record up to Launch RAM `0xfc4e`; this is the same rule as
Orchard's `src/orchard/apple/bluetool.py`):

| Module | Size | sha256 of the HCD stream |
| --- | --- | --- |
| Hercules Murata | 171,144 B, 835 Write RAM records | `d2f1bdce8a619d6a6794f49c19ed988f40e104cff74e0f21b282aeeb1f6a9fc2` |
| Hercules USI | 171,141 B, 835 Write RAM records | `796ac1f6d70056d01772a681cf2450b431395d0df175dea316e07d524fadc1ca` |

Each stream appears twice in BlueTool, and the two copies are identical.
Both streams set the default address in their config record to bytes
`ac 1f 00 b1 47 43`, i.e. **43:47:B1:00:1F:AC**. That follows the pattern
of the BCM4355C0's 43:55:C0:00:1F:AC, which `btbcm` already treats as "no
address". So the controller probably comes up with this placeholder and
needs the address from the device tree. (It does come up with it: see
"What the boot logs show".)

**Corellium's `hcdpack` does not work for this module.** snowcastle uses it
for the A10. Its matching key is `" <Module> MUR"`, but the 4357 names spell
out `Murata` and add `-E`.

### How the build can get it

(Done on 2026-11-26 the first way, as `scripts/host/brcm-firmware.py`,
shared with Wi-Fi: see "Implemented". The text below is the plan it
followed.)

Apple's code: it never goes into git, and images built with it must not be
published (as for touch, `docs/TOUCH.md`). Two ways:

1. **Build time from the IPSW (preferred, same pattern as
   `scripts/host/touch-firmware.py`).** Orchard at our pinned
   `ORCHARD_COMMIT` (`50d3172f`) already has the pieces:
   - `src/orchard/apple/remote_ipsw.py`: zip → UDIF dmg → APFS → file,
     over HTTP range requests, standard library only, works on the Linux
     build machine.
   - `src/orchard/apple/bluetool.py`: the HCD selected by its sha256.
   - The `bluetool-hcd@1` recipe step (`recipe.py`).

   Orchard's D221 recipe (`devices/d221/firmware.json`) already reads
   rootfs files for Wi-Fi but has no Bluetooth output yet. Its d111, j120 and
   j172 recipes show the form: input
   `{"ipsw": {"rootfs": "usr/sbin/BlueTool"}}`, outputs
   `lib/firmware/brcm/BCM.apple,<board>-MUR.hcd` / `-USI.hcd` pinned by
   sha256. A `scripts/host/bt-firmware.py` (or an extra output set in
   `touch-firmware.py`) would write `firmware/brcm/` from the two hashes
   above. `build-lineage.sh` would then copy it to snowcastle's
   `prebuilts/firmware/brcm/`, which ends up as `/vendor/firmware/brcm/`.
   `firmware_class.path=/vendor/firmware/` is already on the command line.
2. **On the phone (fallback).** snowcastle's
   `configs/scripts/generate_firmware` already mounts the iOS root volume
   read-only at boot and runs `hcdpack` on BlueTool for D11/D111/J172. A
   D22/D221 case would need our own extractor instead of `hcdpack`. That
   depends on the phone's iOS volume, which is why touch moved away from
   on-phone files.

### Calibration, regulatory table, address

- **Taurus calibration.** m1n1 already copies it. Our pinned m1n1 has
  `dt_set_bluetooth()` in `src/kboot.c`, which finds the A9-A11 layout
  (`/arm-io/uartN/bluetooth`, `adt_find_arm_io_function`) and copies
  `bluetooth-taurus-calibration` into `brcm,taurus-cal-blob` of the node
  behind the DT alias `bluetooth0`. If the property is missing it prints
  `ADT: Failed to get ... Replaced module?`. (On the phone it prints that
  only for a second property it also looks for,
  `bluetooth-taurus-calibration-bf`: see "What the boot logs show".)
- **Sending it to the chip.** Orchard has
  `btbcm_send_calibration()` (vendor command `0xfd97`, 230-byte blocks) and a
  regulatory sender (`0xfd98`). That is OrchardLinux/linux `69dabe638f`,
  Orchard patch `drivers/bluetooth/0013`, "nothing calls them yet", and it is
  not in our kernel pin. Whether the BCM4357B1 takes the Taurus format is
  open: BlueTool has both "Chipset does not support taurus cal" and an
  "old calibration EDR data" path. The rx/tx calibration properties are not
  passed by m1n1 at all.
- **The board's regulatory table** is a single HCI command inside BlueTool.
  Orchard extracts it by virtual address for J120
  (`bluetool-regulatory@1`). The D221 address is not known.
- **Device address.** The IPSW ADT has
  `/chosen/mac-address-bluetooth0 = macaddr/btaddr,syscfg/BMac/6`, which
  iBoot fills in. m1n1's `dt_set_mac_addresses()` writes it, byte-swapped, as
  `local-bd-address` into the node behind alias `bluetooth0`. `hci_bcm` uses
  it only when `btbcm` marks the controller's own address invalid
  (`hci_bcm.c`: `HCI_QUIRK_INVALID_BDADDR` → `HCI_QUIRK_USE_BDADDR_PROPERTY`).
  That needs 43:47:B1:00:1F:AC in `btbcm_check_bdaddr()`'s list.

Basic Bluetooth works on Orchard's older Apple boards (iPad Air 2, A2DP and
HFP) without any calibration being sent, so the first test can go without
it.

## Linux side

**Already in our Android kernel** (OrchardLinux/linux at
`ANDROID_LINUX_COMMIT` `ef92d0d3`; `/Volumes/xdroid-kbuild/android-out/.config`):

- `CONFIG_BT=m`, `BT_HCIUART=m` with `BT_HCIUART_SERDEV`, `_H4` and `_BCM`,
  `BT_BCM=m`, `RFKILL=m`, `BT_DEBUGFS=y`, `SERIAL_SAMSUNG=y`,
  `SERIAL_DEV_BUS=y`, `SERIAL_DEV_CTRL_TTYPORT=y`, `GPIO_MACSMC=y`.
  `bluetooth.ko`, `rfkill.ko`, `btbcm.ko` and `hci_uart.ko` are built.
  snowcastle's `Pauli1Go-additions.config` is where `BT_HCIUART(_BCM)` comes
  from.
- **The UART divisor for 3 Mbit/s.** `samsung_tty.c` has
  `"apple,t8010-uart"` with variable oversampling (4-16, Pauli1Go's "add Apple
  T8010 baud rate support", `607636baa6`). From 24 MHz, 3,000,000 baud is
  exact: oversampling 8, divisor 1. Orchard's
  `t7001-air2: Run Bluetooth at 3 Mbit/s` (`dcd9a2a086`) confirms this on an
  A8X: the firmware loaded in 0.83 s instead of 8.2 s, and A2DP stopped
  crackling. The plain `"apple,s5l-uart"` (fixed ×16) tops out at 1.5 Mbit/s.
  That is the A10 iPhone 7's `max-speed`, and it is also what iPhOmarchy's
  draft uart1 node would get.
- **serdev Bluetooth on Apple UARTs works.** The A7 to A10 boards in the same
  tree have it (`t8010-7.dtsi`, `t8010-ipad7.dtsi`, `s800x-ipad5.dtsi`,
  `t7001-air2.dtsi`): a `bluetooth` child of `serialN` with `shutdown-gpios`,
  `device-wakeup-gpios`, `current-speed`/`max-speed` and `uart-has-rtscts`.
  iPhOmarchy's comment that "samsung_tty has no serdev support"
  (`patches/0001-t8015-add-spi1-and-uart1.patch`) is wrong. serdev sits on
  top of any tty port.
- **`hci_bcm` already has Apple entries** (BCM4355C0/C1, BCM4350C2). Some
  have per-board quirks (`set_baudrate_before_patch`,
  `wake_before_power_cycle`, `broken_read_transmit_power`,
  `fixup_le_adv_report_evt_type`). There is nothing for the BCM4357B1. Its
  `lmp_subver` is not in `btbcm`'s UART table, so `btbcm` calls it "BCM" and
  asks for **`brcm/BCM.apple,d221.hcd`**, then `brcm/BCM.hcd`. The board name
  is the root `compatible[0]`. (Corrected by the boot logs of 2026-11-28:
  the table does match, under the name BCM4349B1, so the first requests
  are for `brcm/BCM4349B1.apple,d221.hcd` and `brcm/BCM4349B1.hcd`.
  `brcm/BCM.apple,d221.hcd` is the third name tried, and it loads.)

**Missing in our tree** (when this was researched; the first two are in
kernel patch 0014 since 2026-11-26):

- **No `serial1` node in `t8015.dtsi`** (only serial0).
- **No Bluetooth node** for any A11 board, in our tree or in Orchard's main
  (as of 2026-11-24). Orchard's `devices/d221/device.toml` lists
  `bluetooth_input = "missing"`. iPhOmarchy (iPhone 8 Plus, same SoC) lists
  "Bluetooth (BCM4357, UART) ❌ queued" and has only a commented-out child
  node.
- **Host wake is not available.** `gpio-macsmc` has no interrupt support, so
  SMC PMU event 10 cannot be an IRQ yet. `hci_bcm` works without it: no
  runtime wake by the controller, the UART stays open.
- **Newer Orchard work, not in our pin:**
  - `df70f5093d` "hci_bcm: Load the Patchram of the Apple module vendor":
    with `apple,wlan = <&wifi0>` it asks for `BCM.apple,<board>-MUR.hcd` /
    `-USI.hcd`.
  - `c84557664d` "brcmfmac: pcie: Record the Apple module vendor in the
    device tree": brcmfmac writes `apple,module-vendor` from the OTP.
  - `69dabe638f`: the calibration senders.
  - `b8e16e471a` "brcmfmac: pcie: Add BCM4357 support".

  OrchardLinux/linux rebases, so we take these with a pin bump or a
  cherry-pick, not a merge.

A10 (Pauli1Go): Bluetooth works on the iPhone 7 and iPad 7. The commits are
`dae61536e1` "Add iPhone 7 Bluetooth" and `3444812cd9` "hci_bcm: add Apple
J172 BCM4355C1 support", and Orchard imported them
(`kernel/patches/import/pauli1go/0052-0092`). Hoolock upstream has no
Bluetooth commits.

## Android side

- **The HAL is already there:** `android.hardware.bluetooth-service.default`
  (AOSP `hardware/interfaces/bluetooth/aidl/default`), pulled in by
  mainline/common (`optional/options.mk`: `TARGET_BLUETOOTH_HAL ?=
  default-aidl`). The phone runs it: `logs/console-20261126-200555-android.log`
  has "started service 'vendor.bluetooth-default'" and
  `IBluetoothHci/default` registered.
- **How it reaches the hardware** (`BluetoothHci.cpp`,
  `net_bluetooth_mgmt.cpp`):
  1. It unblocks rfkill.
  2. It waits on the kernel's mgmt socket for an `hci` index. The wait has no
     timeout.
  3. It binds `HCI_CHANNEL_USER` on it and passes raw HCI to the Android
     stack.

  If no Bluetooth socket can be opened, it falls back to a raw H4 tty
  (`vendor.ser.bt-uart`, default `/dev/hvc5`). **This is the "Linux HCI"
  HAL we want.** The kernel does the UART, firmware, power and address work;
  the HAL only forwards packets. No extra HAL or btlinux is needed.

  Today there is no `hci0`, so the HAL never completes `initialize`. That is
  probably where the Bluetooth app's crashes come from (inferred).
  (Written on 2026-11-26. The kernel registers `hci0` at every boot since
  2026-11-28; whether the HAL now completes and the crashes stopped is
  not recorded.)
- **Permissions.** mainline/common has `hal_bluetooth_default.te`
  (`rfkill_device`) and `set_bdaddr.te`. We boot with
  `androidboot.selinux=permissive`, so policy gaps will not block the first
  test.
- **The raw tty route** (`vendor.ser.bt-uart=/dev/ttySAC1`) is not usable on
  its own: nothing would load the Patchram, switch the baud rate or drive
  REG_ON.
- **User channel and firmware.** The kernel loads the firmware when `hci0`
  registers (auto power-on). Over a serdev `hci_uart`, closing the device does
  not power the chip off (`hci_serdev.c`: only with
  `HCI_QUIRK_NON_PERSISTENT_SETUP`, which `hci_bcm` does not set). The
  Patchram survives the Android stack's HCI Reset.
- Kernel-side quirks such as `broken_read_transmit_power` only matter to the
  kernel's own stack. With the user channel, Android's stack talks to the
  controller directly.

## What Bluetooth shares with Wi-Fi

- **One chip and module.** BCM4357B1 on a "Hercules" module from Murata or
  USI. Wi-Fi is on PCIe (port 3), Bluetooth on uart1.
- **Separate power enables.** WL_REG_ON is SMC GPIO 14 (`gP0e`), BT_REG_ON is
  SMC GPIO 9 (`gP09`). Separate wake lines: Wi-Fi device wake is AP GPIO 40,
  BT_WAKE is AP GPIO 2. Separate host-wake events: SMC PMU 4 and 10. Whether
  the BT core runs with Wi-Fi powered off is not verified.
- **The module vendor** is read once, from the Wi-Fi OTP. It selects both the
  Wi-Fi NVRAM (`-GINS-m`/`-u`) and the Bluetooth Patchram (MUR/USI). With
  Orchard's vendor patch, Bluetooth waits (deferred probe) until brcmfmac has
  recorded it. (Not so in our build: brcmfmac does not read the BCM4357's
  OTP, and Orchard's vendor patches are not taken. One build setting,
  `BRCM_MODULE_VENDOR`, picks both files.)
- **Coexistence** is inside the chip. The Wi-Fi firmware takes
  `bcom.btc.params` from the ADT's wlan node, and the BT node says `coex = 2`.
  There are no extra GPIOs.
- **Firmware source.** Both come from the same system image: Wi-Fi from
  `AppleBCMWLAN.dext/Firmware/C-4357__s-B1/`, Bluetooth from BlueTool. The
  same recipe runner can fetch both.

## Open questions

State on 2026-12-07, from "What the boot logs show": 2 is answered, 3 to
5 are answered as far as the kernel's setup goes, 1, 6 and 7 are open.
New and open: whether `hci0` carries the unit's address, and whether
Android's HAL takes `hci0`.

1. Murata or USI on our unit. The Wi-Fi bring-up answers it: brcmfmac's
   NVRAM choice, or Orchard's `apple,module-vendor`. On iOS it would be
   MobileGestalt `WifiVendor`, but we have no live iOS access now.
   **Still open.** The Wi-Fi bring-up did not answer it: brcmfmac does
   not read this chip's OTP and takes the NVRAM the build gives it
   (`docs/WIFI.md`, open question 1). Jailbroken iOS has been reachable
   since (`docs/STORAGE.md`, sessions 1 and 3), so the iOS check is
   possible; it is not recorded as done.
2. The BCM4357B1's `lmp_subver` and default address as the controller
   reports them. The first boot will log both. **Answered (2026-11-28):**
   `btbcm` names it BCM4349B1 (002.002.014), and the default address is
   the Patchram's placeholder, 43:47:B1:00:1F:AC.
3. Whether `"apple,t8010-uart"` (variable oversampling) is right for the A11
   UART. A7, A8X, A9 and A10 all use it. **The logs fit it:** the
   Patchram (171 KB) loads in 1.3 to 1.5 s without an error; at 115200
   baud it would take about 15 s. No data link has been tested.
4. The pin mux for RX/CTS (211-214 assumed). **RX is right:** the
   controller's answers arrive. Nothing tested RTS/CTS on their own.
5. Whether `hci_bcm` needs any of the Apple quirks
   (`set_baudrate_before_patch`, `wake_before_power_cycle`) for this chip.
   **Not for setup:** it completes without them in every logged boot.
6. Calibration format for the 4357 (Taurus or rx/tx) and the D22 regulatory
   table address in BlueTool. Open.
7. Throughput without UART DMA (16-byte FIFO, PIO) at 3 Mbit/s. Open.

## Plan

This is the plan as written before the implementation, kept as the
record. State on 2026-12-07:

- Step 1: done on 2026-11-26, kernel patch 0014 (without `apple,wlan`).
- Step 2: the `btbcm` address entry is done, kernel patch 0015. The
  `lmp_subver` entry turned out not to be needed (the table already
  names the controller, as BCM4349B1). Orchard's vendor Patchram commits
  are not taken; a `bcm_device_data` of its own has not been needed for
  setup.
- Step 3: done on 2026-11-26, `scripts/host/brcm-firmware.py`; the build
  installs `BCM.apple,d221.hcd` and both vendors' files.
- Steps 4 and 5: nothing was changed, as planned.
- Step 6: not run as written. The kernel's lines of its success list are
  in the boot logs since 2026-11-28 ("What the boot logs show"); the
  unit's address, the HAL and pairing are not confirmed.
- Step 7: open.

1. **Device tree** (a new `kernel/android-patches/00xx-arm64-dts-apple-t8015-x-droid-bluetooth.patch`):
   - `t8015.dtsi`: add `serial1: serial@22e604000` with
     `compatible = "apple,t8015-uart", "apple,t8010-uart", "apple,s5l-uart"`,
     `reg = <0x2 0x2e604000 0x0 0x4000>`, `reg-io-width = <4>`,
     `interrupts = <AIC_IRQ 283 IRQ_TYPE_LEVEL_HIGH>`, the `clkref` pair like
     serial0, `power-domains = <&ps_uart1>`, `status = "disabled"`.
   - `t8015-x.dtsi` (or `t8015-d221.dts`): add aliases
     `serial1 = &serial1;` and `bluetooth0 = &bluetooth;` (the second one is
     what m1n1 looks for).
   - Add a pinctrl group `APPLE_PINMUX(211, 1)` … `(214, 1)`.
   - Add `&serial1 { uart-has-rtscts; status = "okay"; bluetooth: bluetooth { ... } }`
     with:
     - `compatible = "apple,d221-bcm4357b1-bt", "brcm,bcm4345c5"`. The
       fallback matches today's `hci_bcm` without a C change, as on the
       iPhone 7.
     - `current-speed = <115200>`, `max-speed = <3000000>`.
     - `shutdown-gpios = <&smc_gpio 9 GPIO_ACTIVE_HIGH>`.
     - `device-wakeup-gpios = <&pinctrl_ap 2 GPIO_ACTIVE_HIGH>`.
     - Later: `apple,wlan = <&wifi0>`.
2. **Kernel C** (small):
   - `btbcm.c`: add `43:47:B1:00:1F:AC` to the default-address list, so m1n1's
     `local-bd-address` is used.
   - After the first boot, add the logged `lmp_subver` to
     `bcm_uart_subver_table`.
   - Then, if needed, give the `apple,d221-bcm4357b1-bt` entry its own
     `bcm_device_data`.
   - Take Orchard's vendor Patchram commits (`df70f5093d` + `c84557664d`)
     once Wi-Fi probes.
   - No config change: everything is already `=m`/`=y`.
3. **Firmware:** build-time recipe as above. Until the vendor patch is in,
   install the matching file as `/vendor/firmware/brcm/BCM.apple,d221.hcd`.
   Afterwards install both as `BCM.apple,d221-MUR.hcd` and `-USI.hcd`.
4. **m1n1:** nothing to change. The alias is enough.
5. **Android:** nothing to change for the first test. The default AIDL HAL is
   in the image.
6. **First test** (serial console, after booting the new payload):

   ```
   dmesg | grep -i -E 'bluetooth|hci|bcm|serial@22e604000|ttySAC1'
   ls /sys/class/bluetooth
   cat /sys/kernel/debug/bluetooth/hci0/identity /sys/kernel/debug/bluetooth/hci0/hci_version
   logcat -d | grep -i -E 'android.hardware.bluetooth|hci interface|bt_hci'
   cmd bluetooth_manager enable; sleep 3; dumpsys bluetooth_manager | head -40
   ```

   Success looks like this:
   - `dmesg` shows `BCM: chip id …`, then `BCM 'brcm/BCM.apple,d221.hcd'
     Patch`, then the local name `BCM4357B1 Olympic Hercules-E Murata` (or
     `USI`). The name shows which vendor's Patchram loaded.
   - `hci0` exists, and its identity is the unit's address, not
     43:47:B1:00:1F:AC.
   - logcat shows `hci interface 0 ready`, and `dumpsys` reports state ON.
   - Settings → Connected devices → Pair new device lists nearby devices.

   How it can fail:
   - `BCM: Reset failed (-110)`: wrong pins, baud, flow control or REG_ON
     polarity.
   - `firmware Patch file not found`: wrong name or path.
   - Timeouts after the baud switch: try `max-speed = <1500000>`.
7. **Then:** Orchard's calibration/regulatory senders, host wake once
   `gpio-macsmc` gets IRQs, A2DP/HFP checks, and a `docs/POWER.md`
   measurement with Bluetooth on.

## Risks

- **Wrong Patchram vendor.** It loads without an error but runs the radio
  with the other module's config. Do not hard-link one vendor's file for all
  units. (Stands on 2026-12-07: the build installs Murata's file unless
  `BRCM_MODULE_VENDOR=usi` is set, Murata's is what loads on the phone, and
  the unit's vendor is not known.)
- **Pin mux and the A11 UART divisor are inferred.** A wrong mux can drive a
  pin that something else uses. Check the four pins' config before trusting
  the group.
- **3 Mbit/s PIO with a 16-byte FIFO** depends on RTS/CTS working. The
  fallback is 1.5 Mbit/s.
- **No calibration or regulatory table** gives weaker or non-compliant RF.
  It is fine for a bring-up test.
- **No host wake** means no wake-on-Bluetooth from suspend (there is no
  suspend yet anyway). (Since 2026-11-28 there is: suspend-to-idle works,
  `docs/POWER.md`, and kernel patch 0019 keeps the Bluetooth UART's power
  domain on over it. What a suspend does to a Bluetooth connection has
  not been tested.)
- **Kernel BTF mismatches.** The 2026-11-23 boot showed
  `failed to validate module [rfkill] BTF: -22`, and `bluetooth.ko` needs
  `rfkill.ko`. The 2026-11-26 log has no such line. Check `lsmod` for
  `rfkill`/`bluetooth` on the first test. (The logs of 2026-11-28 and
  2026-11-29 have no such line either; `bluetooth.ko`, `btbcm.ko` and
  `hci_uart.ko` load and `hci0` gets its rfkill device.)
