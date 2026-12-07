# Proximity and ambient light sensors (phase 5)

**Status (2026-12-07):** research only, nothing built or tried on the
phone. This page was written on 2026-11-26 and nothing has been done on it
since: no step of the [plan](#plan) is started, no AOP firmware script,
kernel patch or device-tree node exists, and every
[open question](#open-questions) is still open. What other projects had
reached is given as of 2026-11-26 and has not been checked again.
Android has no light and no proximity sensor: automatic brightness is off and
the screen stays on during calls. This page says where the two sensors are,
what iOS does with them, what Linux already has, and how to bring them up.

Short answer:

- **Both sensors sit behind the Always-On Processor (AOP).** They hang off
  the AOP's own I2C masters, not off a bus the AP drives. Linux can only reach
  them by starting Apple's AOP firmware and talking to its services.
- **That is not a large reverse-engineering project any more.** Orchard has
  an AOP driver for the A9, A10 and A10X, and on 2026-11-26 it started the
  **A11's** AOP on the iPhone 8 Plus (accelerometer, gyroscope and barometer
  work). On that phone the firmware also finds its light sensor and the
  proximity sensor.
- What is left for us: the D221 device tree node and firmware, a fix so that
  Linux's AOP GPIO interrupts don't collide with the AOP's (the iPhone X
  touchscreen uses one), two small IIO drivers whose report formats still have
  to be read out of iOS, and the Android HAL and configuration.
- There is no simpler route. Neither sensor is on an AP bus. Proximity alone
  is not easier than light: it is the harder of the two.

Throughout, **certain** means read from Apple's files or from source code, and
**inferred** means a conclusion from names, layouts or other devices.

## Where the sensors are

Source: `DeviceTree.d221ap.im4p` from the pinned iOS 16.7.16 IPSW
(`.cache/ios/adt.bin`, fetched by `scripts/host/ios-files.py`). This is the
IPSW's copy, before iBoot fills in per-unit values.

**Certain:**

| ADT node | What it says |
| --- | --- |
| `/arm-io/aop` | `compatible = iop,t8015`, `role = AOP`. `reg`: `0x2_34800000` (0x20000: the coprocessor's control block, mailbox inside), `0x2_34e00000` (0x160000: its SRAM), `0x2_34000200` (0x100), `0x2_352b003c` (8). Interrupts 151, 150, 153, 152. |
| `/arm-io/aop/iop-aop-nub` | `compatible = iop-nub,rtbuddy-v2` (RTKit). `firmware-name = iphone10baop`; `region-base/size` = the SRAM above; `aop-target = 0`, `aop-memory-alignment = 0x80`, `has-baseband`, `aop-fr-timebase = 1`, `watchdog-enable`. |
| `.../iop-aop-nub/prox` | `device_type = prox`, HID usage page 0xff00, usage 8; `prox-calibration = syscfg/PxCl` (iBoot replaces it with this unit's record); `function-saca` pointing at `/sacm` ("SACA", "prox"). |
| `.../iop-aop-nub/*` (others) | `accel`, `gyro`, `compass`, `pressure`, `spherecontrol`, `SPUApp`, `aop-mca`, `turtle`, `aop-button`, `aop-smart-cover`, `aop-audio`, `smc-control`. |
| (no node) | **There is no `als` node anywhere in the D221 ADT**, and no `alsCalibration` property. The AP's I2C buses (`i2c0`-`i2c3`, `smc-i2c1`) carry no light or proximity sensor. |
| `/arm-io/aop-gpio` | The AOP's GPIO block (`0x2_340f0000`), 7 interrupt groups on AIC 135-141, `supported-int-groups = 4 5 6`, `wake-no-interrupt-group = 4`. |
| `/arm-io/spi1/multi-touch` | The touchscreen's interrupt is AOP GPIO 21 with flags `0x06000001`; `function-set_int_config` switches it between `0x06000001` and `0x04000001`. |

**Inferred:** the top byte of the touch interrupt flags is the interrupt
group: the AP (iOS) uses groups 4-6 of the AOP's GPIO block and leaves groups
0-3 to the AOP firmware. This matters for the GPIO fix below.

The sensors themselves are named in the AOP firmware (next section), which
reaches them over its own buses (`i2cm0`, `i2cm1`, `spi0`):

| Sensor | Chip (certain: firmware strings) | Notes |
| --- | --- | --- |
| Ambient light | **CT721** (also accepts CT723), Apple's names "IceFish"/"IceFish2" | Six channels (CH0-CH5), lux and colour temperature (CCT), dynamic gain and integration time, occlusion detection, a wake hint for the display. A colour (True Tone) sensor. |
| Proximity | **VL62L0**, run by a "Doppler" sub-firmware inside the AOP image | Presumably an STMicroelectronics FlightSense part (inferred from the VL prefix). Modes STBY, ACT, LOW, PKT (pocket), MON, TRIGGRD, HIFREQ. It skips scans that overlap a Face ID ("Pearl") scan window. iOS's prox driver also reads flood-illuminator calibration (`floodCalibrationCurrent`), which fits a sensor in the TrueDepth module (inferred). |

## What iOS does

Source: the pinned kernelcache (`.cache/ios/kernelcache.macho`), read with
`tools/re/kc.py`: kext personalities, strings and a few disassembled
functions. Static analysis only.

### Driver stack (certain)

```
AppleA7IOPV4            (iop,t8015)          coprocessor control
  RTBuddyV2             (iop-nub,rtbuddy-v2) RTKit
    RTBuddyEndpointService "AOPEndpoint1..32"
      AppleSPU                                one per endpoint: rings, ready reports
        AppleSPUHIDInterface / AppleSPUHIDDevice   HID over AOP
          IOHIDInterface
            AppleProxHIDEventDriver   usage 0xff00/8   (com.apple.driver.AppleProxDriver)
            AppleSPUCT721            usage 0xff00/4   (com.apple.driver.AppleALSColorSensor)
```

- The light sensor matches by HID usage (0xff00/4) and by the manufacturer
  string the AOP reports. `AppleSPUCT721` handles "IceFish" and "IceFish2"
  (CT720 = "Firefish", CT725 = "FoxBat" and others are siblings).
- `AppleSPU` logs messages as `seq=%x cat=%x payloadSize=%x`, keeps tx, rx
  and "historical" queues per endpoint, and announces each service by name in
  a "ready report". That is the AFK/EPIC transport that Asahi and Orchard
  implement.
- `AppleProxHIDEventDriver` sets properties named `ProxDetectionMode`,
  `DetectionMode`, `HostStateNotification`, `DisplayState`,
  `ReceiverProximityReset`, and reads `prox-calibration` and the `function-saca`
  link. Its personality says `NeedsHostState`. So proximity is not
  free-running: a client asks for a detection mode (the firmware logs "AOP
  Client mode subscribe").

### Light sensor report layout (certain for iOS's HID report)

`AppleSPUCT721::handleInterruptReport` (16.7.16 at `0xfffffff006083994`)
needs at least 0x4b bytes and reads, at byte offsets into the report:

| Offset | Field |
| --- | --- |
| 0x0d, 0x11, 0x15, 0x19, 0x1d, 0x21 | CH0-CH5, u32 each |
| 0x25 | lux, float |
| 0x39 | gain, u16 |
| 0x3b | CCT, float |
| 0x43 | integration time, u32 |

**Open:** how these offsets map onto the EPIC report payload Linux sees (iOS
adds or strips a header on the way). Asahi's driver reads lux as a float at a
per-chip offset too (below), so the shape is the same.

### Firmware loading (certain)

- `BuildManifest.plist` for d221ap: the `AOP` entry
  (`Firmware/AOP/aopfw-iphone10baop.im4p`) has `IsLoadedByiBoot = false` and
  `IsFUDFirmware = true`. **iBoot does not start the AOP; iOS loads it.** So it
  is not running when m1n1 hands over to Linux, and Linux has to load it (as on
  the A9-A10, unlike Macs).
- `AppleSPUFirmwareService` (matching `role = AOP`) takes the image apart,
  maps the external segment ("`%s_ext`", `__ETEXT`/`__EDATA`) and patches
  boot arguments into the image ("RTBuddyPatchBay").
- Which ADT properties become which boot argument: a static table in
  `AppleSPU` (initialiser at `0xfffffff00579e9e8`), decoded:

  | Boot argument | From ADT property | In our firmware? |
  | --- | --- | --- |
  | `AOPt` | `aop-target` | yes (0 on D221) |
  | `alig` | `aop-memory-alignment` | yes (0x80 on D221) |
  | `bbOn` | `has-baseband` | yes (present on D221) |
  | `napE`, `ltup`, `Rtnt`, `poLP`, `k2LP`, `bFST`, `aALT`, `ri2c`, `k2PI`, `kIOD`, `si2c`, `pETr`, `adbg` | `spu-nap`, `light-em-up`, `aop-retention`, `potassium-low-priority`, `k2-low-priority`, `bosch-high-odr`, `aop-accel-alternate`, `allow-raw-i2c`, `k2-pkg-id`, `k2-int-opendrain`, `limit-i2c-bus-frequency`, `pressure-ext-trigger`, `aop-audio-debug` | yes; none of these properties is in the D221 ADT, so they stay 0 |
  | `pxen` | `enable-doppler` | **no**: this firmware has no proximity on/off switch |
  | `lALT`, `aPrx`, `smbC`, ... | `als-alternate`, `alternate-prox-gpio`, `aop-i2c-conf`, ... | no |

### ALS calibration (open)

iOS sends `AppleSPUCT721` calibration to the AOP ("Send calibration data
(size = %d) to the AOP driver", source "SysConfigCalibration"). The D221 ADT
has no `alsCalibration` property (m1n1's `dt_set_als()` looks for one below an
I2C bus, which fits the iPad Pro 2's CT709, not us). Where iOS gets the CT721
record is not known yet. The firmware logs "ALS sensor is calibrated" only
when it has one, so it runs uncalibrated without; the lux scale may then be
off, which matters less for automatic brightness than for a lux meter.

## The AOP firmware

Source: `Firmware/AOP/aopfw-iphone10baop.im4p` from the pinned IPSW (read with
range requests, 1.2 MB; not committed). **Certain:**

- The IM4P payload (type `aopf`) is not compressed. It is a serialized
  dictionary (`OSSerializeBinary`, magic `0xd3`) holding two segments:
  - `AOP`: the main image, 0x11a4e0 bytes, Target `iphone10baop`, built by
    `AppleSPUFirmwareBuilder-427.100.4`;
  - `AOP_ext`: 0xa2e0 bytes, `Address 0x01158000`, `Tag 0x454330` ("EC0"),
    `Segment __ETEXT`.
- The main image is 32-bit ARM, linked at `0x01000000` (the same base as the
  A11 GPU firmware), `RTKit-2062.142.1.release`. Its RTKit header (`uuid` at
  +0x20) is **version 5**; the boot argument block is at +0x1199d0, 0x230
  bytes.
- Boot arguments in the block: `STKG ri2c poLP bbOn EC0p ED0p nCal aclH napE
  aALT k2LP k2PI bFST kIOD pETr Rtnt pClk cClk ltup AOPt si2c alig adbg RTSZ
  DSRL DSVS DSCL DSZS DSZL TUNS TUNZ RTTO McRA SOC_ SOCR CpAd WrAd DEVf NClk
  PRNG ECID NONC`. The A10 loader fills `PRNG`, `ECID`, `NONC` and `EC0p`;
  Asahi's (Macs) `EC0p`, `nCal`, `alig` and `AOPt`.
- Sensor drivers inside: BMI262/BMI282 (accel/gyro), HSCDT600A (compass),
  BMP284 (pressure), CT721 (light), VL62L0 (proximity, "DopplerFirmware-96.1.0"),
  AOP touch-to-wake, voice trigger, haptics/speaker amp (CS35L25), SMC link,
  ISP "sphere" control.
- Service name strings next to the drivers: `als` (after "AOP Sensors", next
  to `ALSCT721.cpp`), `prox`, `wakehint`.

**Inferred:** the firmware announces its light and proximity services as
`als` and `prox` (the names Linux's AOP driver binds device tree children by).
The iPhone 8 Plus run (below) saw 26 services; the D221 list has not been
seen.

## Linux status

| Project | AOP / these sensors | Applies to us |
| --- | --- | --- |
| [Asahi Linux](https://github.com/AsahiLinux/linux) (`asahi` branch) | `drivers/soc/apple/aop.rs` (AFK/EPIC over RTKit), `drivers/iio/common/aop_sensors/aop_als.rs` (light), `aop_las.rs` (lid angle). All Rust. On Macs **iBoot has already loaded the AOP firmware**: the driver patches four boot arguments in SRAM and sets the run bit. The light driver asks the AOP for the sensor's name (property 0xf: "FireFish2" = CT720, "Redbird" = VD6286), picks the lux offset in the report from it (0x1d or 0x28, a float), sends `apple/aop-als-cal.bin` as property 0xb and a report interval of 200 ms as property 0, and exposes `in_illuminance` (processed). | The protocol and the shape of the light driver, yes. Not the boot path (we must load the firmware) and not the code (Rust, and we describe, not copy). No proximity driver. |
| [OrchardLinux/linux](https://github.com/OrchardLinux/linux) `drivers/soc/apple/aop.c` | C driver: loads the main image into SRAM and the external segment into DMA memory, patches boot arguments, AFK/EPIC rings, one child platform device per announced service that has a DT child of the same name, `apple_aop_listen()`/`apple_aop_call()`, service properties and factory calibration from DT properties (`apple_aop_calibrate`). Version-4 and version-5 image headers. `apple,s8000-aop`, `apple,t8010-aop`, `apple,t8011-aop`. IIO drivers: `apple_aop_accel`, `apple_aop_gyro`, `apple_aop_pressure`. Also `drivers/iio/light/ams-ct709.c` (a CT709 on a plain I2C bus, iPad Pro 2). | **Yes: this is the base.** |
| [Orchard PR #260](https://github.com/OrchardLinux/orchard/pull/260) (merged 2026-11-26) | Starts the **A11** AOP on the iPhone 8 Plus (D21): `apple,t8015-aop` with the T8010 settings ("boots with the A10's loader"), AOP and mailbox nodes with accel/gyro/pressure children, an `aop` alias so m1n1 passes the ECID and calibration, firmware `aopfw-iphone10aop.im4p` split into `apple/aop-t8015.bin` and `apple/aop-t8015-ext.bin` by its recipe. Accel, gyro and barometer work. | Same SoC, different board and firmware (`iphone10aop` vs our `iphone10baop`). Proves the loader, transport and RTKit on the A11. |
| [Orchard PR #254](https://github.com/OrchardLinux/orchard/pull/254) | On D21, removes the interrupt controller from `pinctrl_aop`: the AOP arms its own interrupts on its GPIOs (group 0), Linux had chained all seven group lines, an unmapped pending pin kept CPU0 in the handler and the phone locked up. "The iPhone X keeps the interrupt controller, because its touchscreen does use an AOP GPIO interrupt." | **Directly relevant**: we need a different fix (see the plan). |
| [iPhOmarchy](https://github.com/ryzensnyper/iPhOmarchy) (`patches/d21-wifi-suspend-aop/`) | The D21 work behind those PRs: the AOP boots to "AOP IS READY", finds BMI262, HSCDTD601A, BMP284, **CT709, VL62L0** and AD7149, announces 26 services. Raw EPIC calls to an unknown service (`turtle`) froze the phone. | Confirms the prox chip family and that the light and prox drivers run under Linux; no light or prox driver there. |
| [HoolockLinux](https://github.com/HoolockLinux/linux), [A10 port](https://github.com/Pauli1Go/HoolockLinux) | No AOP driver (checked `drivers/soc/apple`, `drivers/iio`). | No. |
| Our Android kernel (`/Volumes/xdroid-kbuild/android-linux`, Orchard snapshot `ef92d0d3`) | The **older** `aop.c` (T8010 only, 961 lines, version-5 header offset hard-coded) and `apple_aop_accel.c`; `CONFIG_APPLE_AOP_T8010`. `t8015.dtsi` has no AOP node, only `pinctrl_aop` (with the interrupt controller, used by the touchscreen) and the `ps_aop_*` power domains (`aop_base` always on). The T8015 ASC mailbox driver (`apple,t8015-asc-mailbox`) and RTKit (protocol 10-12) are there and already run the PMP and the GPU coprocessor. | Needs Orchard's newer `aop.c` plus the T8015 compatible. |
| Our m1n1 (`M1N1_COMMIT`) | `dt_set_aop()` passes `apple,ecid` from `/chosen/unique-chip-id` to the node behind the `aop` alias; `dt_set_als()` copies `alsCalibration` for an I2C sensor. No copy of `prox-calibration` to an AOP child. | ECID yes; prox calibration needs a few lines (or a newer Orchard m1n1). |

**RTKit and endpoints (inferred, well supported):** the A11 AOP speaks the
same RTKit generation as the PMP and GPU firmware we already run (2062.x,
protocol 12), and the same AFK/EPIC layout as the A10 (application endpoints
from 0x20, iOS's "AOPEndpoint1..32"). The iPhone 8 Plus result confirms it on
real hardware.

**Hardware layout for D221 (inferred from the ADT, matches iPhOmarchy's D21
node):** control block `0x2_34800000` (0x4000), mailbox at `+0x8000`
(`0x2_34808000`, `apple,t8015-asc-mailbox`, like the PMP, GPU and SMC
mailboxes), "control" `0x2_34000200`, SRAM `0x2_34e00000` (0x160000),
interrupts 150-153 in send-empty, send-not-empty, recv-empty, recv-not-empty
order (the ADT lists them as 151, 150, 153, 152, the same pattern as the
PMP's and SMC's), power domain `ps_aop_base`.

## Android side

- **HAL.** Snowcastle builds on `device/mainline/generic`, which uses
  `device/mainline/common`. Its `optional/sensors-hal_iio/` turns on with
  `TARGET_SENSORS_HAL := iio`: the sensors multi-HAL
  (`android.hardware.sensors-service.multihal`) with the 1.0 sub-HAL wrapper
  loading `sensors.iio`, which is LineageOS's
  [`hardware/intel/sensors-iio`](https://github.com/LineageOS/android_hardware_intel_sensors-iio)
  (`lineage-23.2`). Snowcastle does not set `TARGET_SENSORS_HAL` today, and
  mainline-generic's `docs/status.md` says the IIO HAL "has not been verified
  to work on this target yet".
- **What the HAL wants.** It scans `/sys/bus/iio/devices`. A channel
  `in_illuminance_*` becomes `TYPE_LIGHT` (on-change); `in_proximity_*`
  becomes `TYPE_PROXIMITY`, flagged **wake-up** and on-change (Android's
  display code only takes a wake-up proximity sensor). Names, vendors and
  ranges can be set with `ro.vendor.iio.<type>.*` properties (e.g.
  `ro.vendor.iio.illuminance.max_range`).
- **Proximity caveat (certain from the source, effect not tested):**
  `transform.c` clamps a proximity value above 1 to 1 and then rounds it with
  the temperature path's `/1000`, which as written always yields 0, and
  `description.c` gives proximity a range of 100 cm. 0 < 100 reads as "near"
  all the time, so the screen would go dark for every call. Expect a small HAL
  patch (or report proximity in a form that survives it; check on the phone).
- **SELinux.** mainline-common allows `hal_sensors_default` to read
  `iio_device` and `vendor_sysfs_iio`, but nothing labels our IIO sysfs nodes
  as `vendor_sysfs_iio`: a `genfs_contexts` line for the AOP's device path is
  needed.
- **Automatic brightness** needs, in the framework overlay
  (`SnowcastleD221FrameworkOverlay/res/values/config.xml`):
  `config_automatic_brightness_available = true`, `config_autoBrightnessLevels`
  (lux thresholds, N entries) and `config_autoBrightnessDisplayValuesNits`
  (N+1 nits), on top of the backlight table snowcastle patch 0014 added
  (`config_screenBrightnessBacklight` 1-255, `config_screenBrightnessNits`
  1.0-625.0). Optional: `def_screen_brightness_automatic_mode` in
  SettingsProvider to turn it on by default, debounce and sensor-rate values.
  A display device config XML (`/vendor/etc/displayconfig/`) can replace all
  of this but is not required.
- **Better nits for that table (certain, ADT `/backlight`):** `LminProduct`
  2.0 nits, `LmaxProduct` 674 nits, `max-nit-value` 750, `DBVMin` 139 and
  `DBVMax` 2047 (our empirical floor is 152), and a 101-point
  `backlight-marketing-table` from 2.0 to 674 nits (16.16 fixed point).
  0014's 1.0-625.0 is a guess; 2.0-674.0 is Apple's.

## Open questions

1. The D221 service list: do `als` and `prox` really show up under those
   names, on which endpoints, and does the firmware send a HID descriptor
   first? (First test below.)
2. The light report as Linux receives it: the lux offset in the EPIC payload
   (iOS's HID report has it at 0x25, Asahi's CT720 at 0x1d) and whether the
   report interval is property 0 as on the Mac and the A10 accelerometer.
3. How to switch proximity on: the detection-mode and host-state messages
   `AppleProxHIDEventDriver` sends, and its report layout. Static work in
   `com.apple.driver.AppleProxDriver` and `AppleSPUHIDDevice`, not guessing on
   the phone (iPhOmarchy's guessed calls froze a D21).
4. Where iOS gets the CT721 calibration, and whether `PxCl` is provisioned
   on our unit. Both can be checked on the live ADT without kernel access: m1n1
   (`m1n1.adt --retrieve`) or iOS user space (`ioreg -l -p IODeviceTree`).
5. Does the AOP need the boot arguments the A10 loader leaves at 0 (`bbOn`,
   `alig`, `TUNS`/`TUNZ` tunables)? D21 ran without them.
6. Does the AOP firmware touch anything Linux uses: AOP GPIO 21 (touch), the
   SMC (its `smc-control` link stays unconfigured), the speaker amp?

## Plan

State on 2026-12-07: not started; all eight steps are open. One thing
has changed around the plan since it was written: the phone now has
suspend-to-idle (`docs/POWER.md`), and kernel patch 0019 keeps the AOP's
power domains (`aop_cpu`, `aop_filter`) on over it. How a running AOP
firmware behaves over a suspend is a new open point for step 4.

Order: kernel transport first, then light (simpler, gives automatic
brightness), then proximity. Each step builds on the previous.

| # | Step | Where | Effort |
| --- | --- | --- | --- |
| 1 | **Firmware.** `scripts/host/aop-firmware.py`, like `touch-firmware.py`: range-read `Firmware/AOP/aopfw-iphone10baop.im4p`, take the IM4P payload, split the serialized bundle into the main image and the `AOP_ext` segment, write `firmware/apple/aop-t8015.bin` and `aop-t8015-ext.bin` (Orchard's names, so their recipe can drop in later), then into snowcastle's `prebuilts/firmware/apple/` like the touch files. Apple's code: never committed, images not published. | host script, build | 0.5 day |
| 2 | **AOP driver.** Bring Orchard's current `drivers/soc/apple/aop.c` and its T8015 patches (PR #260) into `kernel/android-patches`, plus `CONFIG_APPLE_AOP_T8010=y`. Add the AOP and mailbox nodes to `t8015.dtsi` (values above, disabled) and enable them in the iPhone X dtsi with `firmware-name`, the `aop` alias (m1n1 then passes the ECID) and empty `als`/`prox` children. | kernel, DT | 1 day |
| 3 | **AOP GPIO interrupts.** Before the AOP runs: make Linux use only the AP's groups. Patch `pinctrl-apple-gpio.c` to route its interrupts to a configurable group (6, as iOS does for the touchscreen) and list only that group's line (AIC 141) in `pinctrl_aop`, so the AOP's groups 0-3 never reach a Linux handler. The D21 fix (no interrupt controller) does not work here because touch needs AOP GPIO 21. | kernel, DT | 1-2 days |
| 4 | **First test: AOP boots, touch survives.** See below. | phone | 0.5 day |
| 5 | **Light driver.** `drivers/iio/light/apple_aop_als.c` on the `als` service: set the report interval, parse lux from the report, expose `in_illuminance_input` (and optionally the raw channels and CCT). Get the offset from step 4's raw dump and iOS's layout; calibration later, if found (open question 4). | kernel | 2-3 days |
| 6 | **Android light + automatic brightness.** `TARGET_SENSORS_HAL := iio` in snowcastle's `device.mk`; `genfs_contexts` for the IIO node; overlay values above (lux levels and nits; nits table from the ADT); check `dumpsys sensorservice` and `dumpsys display`. | snowcastle | 1-2 days, then tuning |
| 7 | **Proximity, reverse engineering.** From the kernelcache: the mode/host-state messages and report layout (`AppleProxHIDEventDriver`, `AppleSPUHIDDevice`), and from the firmware the `prox` service's properties. Static only. | RE | 2-4 days |
| 8 | **Proximity driver and HAL.** `drivers/iio/proximity/apple_aop_prox.c`: enable in the "call" mode, expose a near/far `in_proximity_raw`; fix the HAL's proximity conversion; then a phone call or a test app with a proximity wake lock. | kernel, HAL | 2-3 days |

Total: about a week to automatic brightness (steps 1-6), another one to two
weeks for proximity (7-8). The uncertain parts are steps 3 (interrupts on the
real phone) and 7 (no one has driven this prox service outside iOS).

### First test (step 4)

Cold boot (see the kexec risk below), with the AOP driver's debug messages on
(`dyndbg="file drivers/soc/apple/aop.c +p"` on the kernel command line, or the
module's `dyndbg=+p`), then on the serial console:

```
dmesg | grep -i -E 'aop|rtkit'
cat /proc/interrupts | grep -i -E 'aop|gpio'
getevent -l   # touch the screen: events must still arrive
```

Success: the firmware boots (RTKit hello, no crash log), the driver lists the
announced services (`endpoint 0x.. channel ..: service als`, `... prox`), the
phone stays responsive for several minutes, and touch keeps working. Failure
modes to recognise: `firmware did not boot`, `-EBUSY` (the AOP was already
started: a kexec boot), or an RCU stall on CPU0 (the interrupt fix is
missing or wrong).

Light (step 5): `cat /sys/bus/iio/devices/iio:device*/name` shows the light
device; `in_illuminance_input` drops when the top of the screen (the sensor
housing) is covered and rises under a lamp. Android (step 6): `dumpsys sensorservice`
lists a Light sensor, the Adaptive brightness switch appears, and the
backlight follows the room.

Proximity (step 8): `in_proximity_raw` flips when a hand covers the top of
the screen; in a call the screen goes dark at the ear and comes back.

## Risks

- **AOP GPIO interrupt lock-up** (certain on D21): if the AOP arms an
  interrupt in a group Linux has chained, CPU0 hangs. Step 3 must be right
  before the AOP is enabled, and the AOP must stay disabled in the DT by
  default until it is.
- **No restart, no kexec** (certain from Orchard's driver): the firmware
  cannot be restarted once stopped; the driver refuses an AOP that is already
  running. A kernel started with `kexec.sh` will not get sensors; only a cold
  boot through `boot.sh` will. Plan sensor tests around that, and keep the
  driver from failing loudly on a kexec boot.
- **Proximity is the uncharted part**: mode messages unknown, raw guessed
  calls froze another A11 phone. Static reverse engineering first.
- **HAL proximity conversion** (likely bug, above): a broken proximity is
  worse than none (screen off for every call). Do not ship proximity in the
  HAL until it reads near/far correctly.
- **Shared hardware**: the AOP firmware also runs the speaker amp, haptics,
  voice-trigger microphones, touch-to-wake and an SMC link. Starting it may
  touch pins or rails Linux uses (touch's GPIO 21, later audio). Watch touch
  and charging in the first test.
- **Calibration**: without the CT721 record lux may be scaled wrong;
  automatic brightness then needs its lux levels tuned by hand.
- **Firmware version**: our image is from iOS 16.7.16 (IPSW), our phone runs
  16.1.1; the AOP image is self-contained, so this should not matter (Orchard
  uses the same IPSW on D21).

## Sources

- Apple files (not committed, fetched locally): `DeviceTree.d221ap.im4p` and
  `kernelcache.release.iphone10b` (`scripts/host/ios-files.py`),
  `Firmware/AOP/aopfw-iphone10baop.im4p` and `BuildManifest.plist` from the
  same IPSW (range requests), iOS 16.7.16 (20H392).
- Kernelcache kexts: `com.apple.driver.AppleSPU`, `AppleProxDriver`,
  `AppleALSColorSensor`, `AppleEmbeddedLightSensor`, `AppleA7IOP`, `RTBuddy`,
  `AppleSPUSphere`; tools `tools/re/kc.py`.
- [OrchardLinux/linux](https://github.com/OrchardLinux/linux) `drivers/soc/apple/aop.c`,
  `drivers/iio/{accel,gyro,pressure}/apple_aop_*.c`,
  `Documentation/devicetree/bindings/iio/light/apple,ct709.yaml`; our snapshot
  in `/Volumes/xdroid-kbuild/android-linux`.
- [Orchard PR #260](https://github.com/OrchardLinux/orchard/pull/260),
  [PR #254](https://github.com/OrchardLinux/orchard/pull/254).
- [iPhOmarchy](https://github.com/ryzensnyper/iPhOmarchy)
  `patches/d21-wifi-suspend-aop/` (README and patch 0025), front page.
- [Asahi Linux](https://github.com/AsahiLinux/linux) `asahi` branch:
  `drivers/soc/apple/aop.rs`, `drivers/iio/common/aop_sensors/`.
- [LineageOS sensors-iio](https://github.com/LineageOS/android_hardware_intel_sensors-iio)
  `lineage-23.2` (`enumeration.c`, `description.c`, `transform.c`);
  `/Volumes/xdroid-kbuild/mainline-common/optional/sensors-hal_iio/`.
- Our m1n1 (`.cache/m1n1-src/src/kboot.c`: `dt_set_aop`, `dt_set_als`);
  snowcastle patch 0014.
